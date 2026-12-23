// dllmain.cpp - IW8-Promethium: discord_game_sdk.dll proxy entry for Call of Duty: MW2019.
//
// The exe is still packed when this DLL loads, so game code must not be read or
// written from DllMain (or from a thread started there). Same staging as iw8-mod:
//   DllMain                               - only swap two import-table entries
//   1st SetUnhandledExceptionFilter call  - exe is unpacked: scan signatures
//   next CreateFileA call                 - install hooks, on the game's own thread
// DiscordCreate finishes whatever is left if either import hook was missed.
#include <windows.h>
#include <atomic>
#include <cstring>
#include "game.hpp"
#include "hooks.hpp"
#include "crashlog.hpp"
#include "iat.hpp"
#include "log.hpp"
#include "version.hpp"

namespace
{
    using SetFilter_t   = LPTOP_LEVEL_EXCEPTION_FILTER(WINAPI*)(LPTOP_LEVEL_EXCEPTION_FILTER);
    using CreateFileA_t = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);

    SetFilter_t   o_SetFilter   = nullptr;
    CreateFileA_t o_CreateFileA = nullptr;
    std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> g_gameFilter{ nullptr };

    std::atomic<bool> g_busy{ false }, g_resolved{ false }, g_hooked{ false };
    std::atomic<int>  g_probes{ 0 };

    // Log where a crash happened, then hand it to the game's own handler.
    LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep)
    {
        const auto* r = ep->ExceptionRecord;
        HMODULE mod = nullptr;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCSTR>(r->ExceptionAddress), &mod))
            GetModuleFileNameA(mod, name, MAX_PATH);
        const char* s = std::strrchr(name, '\\');
        LOG("CRASH code=%08lX at %s+0x%llX", r->ExceptionCode, s ? s + 1 : name,
            (unsigned long long)((const char*)r->ExceptionAddress - (const char*)mod));
        if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
            LOG("  %s address %p", r->ExceptionInformation[0] == 1 ? "writing" :
                r->ExceptionInformation[0] == 8 ? "executing" : "reading", (void*)r->ExceptionInformation[1]);
        auto next = g_gameFilter.load();
        return next ? next(ep) : EXCEPTION_CONTINUE_SEARCH;
    }

    // Two signatures far apart in .text: both present = the exe has been unpacked.
    bool unpacked()
    {
        mem::init();
        return mem::scan("48 83 EC ? E8 ? ? ? ? 48 8B 15 ? ? ? ? 45 33 D2") &&  // R_EndFrame
               mem::scan("E8 ? ? ? ? 48 8B F0 F6 46");                          // Dvar_RegisterBool call
    }

    // Called from every trigger. If the code isn't there yet, do nothing and let
    // the next trigger try again (bounded, so a wrong game build can't cause a
    // scan on every file open).
    void advance(const char* trigger, bool install_hooks)
    {
        if (g_hooked || g_busy.exchange(true)) return;
        if (!g_resolved && g_probes < 200)
        {
            ++g_probes;
            if (unpacked())
            {
                log_open_console();
                LOG("game unpacked (seen at %s, probe %d); base = %p", trigger, g_probes.load(),
                    (void*)GetModuleHandleA(nullptr));
                if (int fails = game::resolve())
                    LOG("WARNING: %d signature(s) failed - those features are disabled", fails);
                crashlog::install();
                g_resolved = true;
            }
            else if (g_probes == 1 || g_probes == 200)
                LOG("%s: game code not found yet (probe %d)%s", trigger, g_probes.load(),
                    g_probes == 200 ? " - giving up, is this really 1.42?" : "");
        }
        if (install_hooks && g_resolved && !g_hooked)
        {
            LOG("installing hooks (from %s)", trigger);
            hooks::install();
            crashlog::hook_com_error();
            g_hooked = true;
            LOG("init complete");
        }
        g_busy = false;
    }

    LPTOP_LEVEL_EXCEPTION_FILTER WINAPI hk_SetFilter(LPTOP_LEVEL_EXCEPTION_FILTER filter)
    {
        auto prev = g_gameFilter.exchange(filter);
        o_SetFilter(crash_filter);
        advance("SetUnhandledExceptionFilter", false);
        return prev;
    }

    HANDLE WINAPI hk_CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                 DWORD disp, DWORD flags, HANDLE tmpl)
    {
        advance("CreateFileA", true);
        return o_CreateFileA(name, access, share, sa, disp, flags, tmpl);
    }
}

// Real signature is EDiscordResult DiscordCreate(DiscordVersion, DiscordCreateParams*, IDiscordCore**).
// Returns 1 as requested. The game is running its own code by now, so it is
// unpacked and this is a safe place to finish init.
extern "C" __declspec(dllexport) int DiscordCreate(long long, void*, void**)
{
    LOG("DiscordCreate called");
    crashlog::move_to_front();
    advance("DiscordCreate", true);
    return 1;
}

BOOL APIENTRY DllMain(HMODULE hMod, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hMod);
        log_open_file(hMod);
        LOG(CLIENT_TITLE);
        const bool a = iat::hook("kernel32.dll", "SetUnhandledExceptionFilter", (void*)hk_SetFilter, (void**)&o_SetFilter);
        const bool b = iat::hook("kernel32.dll", "CreateFileA", (void*)hk_CreateFileA, (void**)&o_CreateFileA);
        LOG("loaded; waiting for unpack (SetUnhandledExceptionFilter=%d CreateFileA=%d)", a, b);
    }
    return TRUE;
}

#ifdef DGS_TEST // harness only, never in the shipped build
#include "commands.hpp"
extern "C" __declspec(dllexport) void dgs_test_exec(const char* line) { commands::execute(line); }
#include "overlay/overlay.hpp"
extern "C" __declspec(dllexport) void dgs_test_frame() { overlay::install(); overlay::apply_pending(); }
#endif
