#include "crashlog.hpp"
#include "game.hpp"
#include "iat.hpp"
#include "log.hpp"
#include "utils/hook.hpp"
#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace crashlog
{
    namespace
    {
        // "module+0xOFFSET" for any address.
        const char* where(const void* addr, char (&out)[96])
        {
            HMODULE mod = nullptr;
            char name[MAX_PATH] = "";
            if (addr && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                           static_cast<LPCSTR>(addr), &mod) && mod)
            {
                GetModuleFileNameA(mod, name, MAX_PATH);
                const char* s = std::strrchr(name, '\\');
                std::snprintf(out, sizeof(out), "%.60s+0x%llX", s ? s + 1 : name,
                              (unsigned long long)((const char*)addr - (const char*)mod));
            }
            else std::snprintf(out, sizeof(out), "%p (no module)", addr);
            return out;
        }

        bool read(const void* from, void* to, std::size_t n)
        {
            SIZE_T got = 0;
            return ReadProcessMemory(GetCurrentProcess(), from, to, n, &got) && got == n;
        }

        // Walk raw stack memory and print anything that is a return address into the
        // game (i.e. preceded by a call). Works where unwinding wouldn't.
        void log_stack(const void* rsp)
        {
            static std::uintptr_t stack[512];
            std::size_t have = 0;
            while (have < 512 && read((const std::uintptr_t*)rsp + have, stack + have, 16 * sizeof(stack[0]))) have += 16;
            char at[96];
            int shown = 0;
            for (std::size_t i = 0; i < have && shown < 24; ++i)
            {
                const std::uintptr_t a = stack[i];
                if (a < (std::uintptr_t)mem::g_base + 0x1000 || a >= (std::uintptr_t)mem::g_base + mem::g_size) continue;
                std::uint8_t b[7];
                if (!read((const void*)(a - 7), b, 7)) continue;
                const bool call = b[2] == 0xE8 || (b[1] == 0xFF && (b[2] & 0x38) == 0x10) ||
                                  (b[5] == 0xFF && (b[6] & 0x38) == 0x10) || (b[4] == 0xFF && (b[5] & 0x38) == 0x10);
                if (!call) continue;
                LOG("    [rsp+%03zX] %s", i * 8, where((const void*)a, at));
                ++shown;
            }
        }

        bool interesting(DWORD c)
        {
            switch (c)
            {
            case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_ILLEGAL_INSTRUCTION: case EXCEPTION_PRIV_INSTRUCTION:
            case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_STACK_OVERFLOW: case EXCEPTION_IN_PAGE_ERROR:
            case EXCEPTION_NONCONTINUABLE_EXCEPTION: case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
            case EXCEPTION_DATATYPE_MISALIGNMENT:
            case 0xC0000374: /* heap corruption */ case 0xC0000409: /* fail fast */
                return true;
            }
            return false;
        }

        LONG CALLBACK on_exception(EXCEPTION_POINTERS* ep)
        {
            const auto* r = ep->ExceptionRecord;
            if (!interesting(r->ExceptionCode)) return EXCEPTION_CONTINUE_SEARCH;

            // Games can fault on purpose and recover, so log each place once.
            static const void* seen[32];
            static volatile LONG count = 0, busy = 0;
            for (LONG i = 0; i < count && i < 32; ++i)
                if (seen[i] == r->ExceptionAddress) return EXCEPTION_CONTINUE_SEARCH;
            if (InterlockedExchange(&busy, 1)) return EXCEPTION_CONTINUE_SEARCH;
            if (count < 32)
            {
                seen[count] = r->ExceptionAddress;
                InterlockedIncrement(&count);
                char at[96];
                LOG("FAULT code=%08lX at %s (thread %lu)", r->ExceptionCode, where(r->ExceptionAddress, at), GetCurrentThreadId());
                if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
                    LOG("  %s address %p", r->ExceptionInformation[0] == 1 ? "writing" :
                        r->ExceptionInformation[0] == 8 ? "executing" : "reading", (void*)r->ExceptionInformation[1]);
                if (r->ExceptionCode != EXCEPTION_STACK_OVERFLOW)
                {
                    const auto* c = ep->ContextRecord;
                    LOG("  rax=%llX rbx=%llX rcx=%llX rdx=%llX rsi=%llX rdi=%llX", c->Rax, c->Rbx, c->Rcx, c->Rdx, c->Rsi, c->Rdi);
                    LOG("  r8=%llX r9=%llX r10=%llX r11=%llX r12=%llX r13=%llX r14=%llX r15=%llX rbp=%llX rsp=%llX",
                        c->R8, c->R9, c->R10, c->R11, c->R12, c->R13, c->R14, c->R15, c->Rbp, c->Rsp);
                    log_stack((const void*)c->Rsp);
                }
            }
            busy = 0;
            return EXCEPTION_CONTINUE_SEARCH; // never handle it, only record it
        }

        void* g_handler = nullptr;

        // ---- the game closing itself --------------------------------------
        using ExitProcess_t = void(WINAPI*)(UINT);
        using TerminateProcess_t = BOOL(WINAPI*)(HANDLE, UINT);
        using MessageBoxA_t = int(WINAPI*)(HWND, LPCSTR, LPCSTR, UINT);
        using MessageBoxW_t = int(WINAPI*)(HWND, LPCWSTR, LPCWSTR, UINT);
        ExitProcess_t o_ExitProcess; TerminateProcess_t o_TerminateProcess;
        MessageBoxA_t o_MessageBoxA; MessageBoxW_t o_MessageBoxW;

        void WINAPI hk_ExitProcess(UINT code)
        {
            LOG("EXIT: game called ExitProcess(%u)", code);
            log_stack(__builtin_frame_address(0));
            o_ExitProcess(code);
        }
        BOOL WINAPI hk_TerminateProcess(HANDLE h, UINT code)
        {
            if (GetProcessId(h) == GetCurrentProcessId())
            {
                LOG("EXIT: game called TerminateProcess(self, 0x%X)", code);
                log_stack(__builtin_frame_address(0));
            }
            return o_TerminateProcess(h, code);
        }
        int WINAPI hk_MessageBoxA(HWND w, LPCSTR text, LPCSTR title, UINT t)
        {
            LOG("MESSAGE BOX: [%s] %s", title ? title : "", text ? text : "");
            return o_MessageBoxA(w, text, title, t);
        }
        int WINAPI hk_MessageBoxW(HWND w, LPCWSTR text, LPCWSTR title, UINT t)
        {
            char b[400] = "", c[100] = "";
            if (text)  WideCharToMultiByte(CP_UTF8, 0, text, -1, b, sizeof(b) - 1, nullptr, nullptr);
            if (title) WideCharToMultiByte(CP_UTF8, 0, title, -1, c, sizeof(c) - 1, nullptr, nullptr);
            LOG("MESSAGE BOX: [%s] %s", c, b);
            return o_MessageBoxW(w, text, title, t);
        }

        // ---- Com_Error ----------------------------------------------------
        utils::hook::detour com_error_hook;
        void com_error_stub(int code, const char* fmt, va_list ap)
        {
            char msg[512] = "";
            if (fmt)
            {
                va_list copy;
                va_copy(copy, ap);
                std::vsnprintf(msg, sizeof(msg), fmt, copy);
                va_end(copy);
            }
            LOG("COM_ERROR code=%d: %s", code, msg);
            log_stack(__builtin_frame_address(0));
            com_error_hook.invoke<void>(code, fmt, ap);
        }
    }

    void move_to_front()
    {
        if (g_handler) RemoveVectoredExceptionHandler(g_handler);
        g_handler = AddVectoredExceptionHandler(1, on_exception);
    }

    void install()
    {
        move_to_front();
        iat::hook("kernel32.dll", "ExitProcess", (void*)hk_ExitProcess, (void**)&o_ExitProcess);
        iat::hook("kernel32.dll", "TerminateProcess", (void*)hk_TerminateProcess, (void**)&o_TerminateProcess);
        iat::hook("user32.dll", "MessageBoxA", (void*)hk_MessageBoxA, (void**)&o_MessageBoxA);
        iat::hook("user32.dll", "MessageBoxW", (void*)hk_MessageBoxW, (void**)&o_MessageBoxW);
    }

    void hook_com_error()
    {
        if (!game::Com_ErrorInternal) return;
        com_error_hook.create((void*)game::Com_ErrorInternal, (void*)com_error_stub);
        LOG("hooked Com_Error @ %p", (void*)game::Com_ErrorInternal);
    }
}
