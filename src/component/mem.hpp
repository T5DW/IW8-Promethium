// mem.hpp - tiny signature scanner + RIP resolver for the IW8 (MW2019) client.
// Self-contained; no dependency on the iw8-mod framework.
#pragma once
#include <windows.h>
#include <psapi.h>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace mem
{
    inline std::uint8_t* g_base = nullptr;
    inline std::size_t   g_size = 0;

    // Resolve the main game module once. The game module is the EXE itself,
    // so GetModuleHandle(nullptr) is what we want (the proxy DLL is loaded
    // into the game's address space).
    inline void init()
    {
        g_base = reinterpret_cast<std::uint8_t*>(GetModuleHandleA(nullptr));
        MODULEINFO mi{};
        GetModuleInformation(GetCurrentProcess(), reinterpret_cast<HMODULE>(g_base), &mi, sizeof(mi));
        g_size = mi.SizeOfImage;
    }

    // Parse an IDA-style pattern string: "E8 ? ? ? ? 48 8B F0".
    // '?' (or "??") is a wildcard byte.
    struct pattern
    {
        std::vector<std::uint8_t> bytes;
        std::vector<bool>         wild;

        explicit pattern(const char* sig)
        {
            for (const char* p = sig; *p;)
            {
                if (*p == ' ') { ++p; continue; }
                if (*p == '?')
                {
                    wild.push_back(true);
                    bytes.push_back(0);
                    ++p;
                    if (*p == '?') ++p;
                }
                else
                {
                    auto hx = [](char c) -> int {
                        if (c >= '0' && c <= '9') return c - '0';
                        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                        return 0;
                    };
                    std::uint8_t v = static_cast<std::uint8_t>((hx(p[0]) << 4) | hx(p[1]));
                    bytes.push_back(v);
                    wild.push_back(false);
                    p += 2;
                }
            }
        }
    };

    // Scan the module's committed, executable-readable pages for the pattern.
    // Returns the address of the first match, or nullptr.
    inline std::uint8_t* scan(const char* sig)
    {
        pattern pat(sig);
        const std::size_t n = pat.bytes.size();
        if (!g_base || n == 0) return nullptr;

        std::uint8_t* const begin = g_base;
        std::uint8_t* const end = g_base + g_size;

        MEMORY_BASIC_INFORMATION mbi{};
        for (std::uint8_t* page = begin; page < end; page += mbi.RegionSize)
        {
            if (!VirtualQuery(page, &mbi, sizeof(mbi))) break;
            constexpr DWORD exec = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
            if (mbi.State != MEM_COMMIT || !(mbi.Protect & exec) || (mbi.Protect & PAGE_GUARD) ||
                mbi.RegionSize < n)
                continue;

            auto* s = static_cast<std::uint8_t*>(mbi.BaseAddress);
            auto* e = s + mbi.RegionSize - n;
            for (std::uint8_t* cur = s; cur <= e; ++cur)
            {
                // Signatures all start with a fixed byte: skip straight to the next one.
                cur = static_cast<std::uint8_t*>(std::memchr(cur, pat.bytes[0], e - cur + 1));
                if (!cur) break;
                std::size_t j = 1;
                for (; j < n; ++j)
                    if (pat.bytes[j] != cur[j] && !pat.wild[j]) break;
                if (j == n) return cur;
            }
        }
        return nullptr;
    }

    // Resolve a RIP-relative reference embedded at `addr + dispOff`:
    //   target = addr + instrLen + *(int32*)(addr + dispOff)
    // For a 5-byte E8/E9, dispOff=1 and instrLen=5.
    inline std::uint8_t* rip(std::uint8_t* addr, int dispOff, int instrLen)
    {
        if (!addr) return nullptr;
        const std::int32_t rel = *reinterpret_cast<std::int32_t*>(addr + dispOff);
        return addr + instrLen + rel;
    }

    // Convenience: resolve a relative CALL/JMP (E8/E9) to its callee.
    inline std::uint8_t* rip_call(std::uint8_t* addr)
    {
        return rip(addr, 1, 5);
    }
}
