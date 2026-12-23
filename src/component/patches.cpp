// patches.cpp - direct in-memory patches + Lua helpers for the offline frontend.
#include "patches.hpp"
#include "utils/hook.hpp"
#include "log.hpp"
#include <windows.h>
#include <cstring>

namespace patches
{
    void lua_pushboolean(iw8::lua_State* L, int b)
    {
        // NB: the game function must be resolved first (game::resolve()).
        if (game::lua_pushboolean)
            game::lua_pushboolean(L, b);
    }

    int __fastcall Lua_ReturnTrue(iw8::lua_State* L)
    {
        lua_pushboolean(L, 1);
        return 1;
    }

    void patches()
    {
        // --- Live_IsInSystemlinkLobby -> mov al, 1. The ret (C3) after the two bytes
        // is the game's own. Only patch if the signature agrees with the address and
        // that ret is there; otherwise this isn't the build we expect.
        auto* addr = reinterpret_cast<std::uint8_t*>(0x14351C610_g);
        if (reinterpret_cast<std::uint8_t*>(game::Live_IsInSystemlinkLobby) == addr && addr[2] == 0xC3)
        {
            DWORD old = 0;
            if (VirtualProtect(addr, 2, PAGE_EXECUTE_READWRITE, &old))
            {
                memcpy((void*)0x14351C610_g, "\xB0\x01", 2); //Live_IsInSystemLinkLobby
                VirtualProtect(addr, 2, old, &old);
                FlushInstructionCache(GetCurrentProcess(), addr, 2);
                LOG("patched Live_IsInSystemlinkLobby @ %p", (void*)addr);
            }
        }
        else LOG("SKIPPED Live_IsInSystemlinkLobby patch: sig=%p expected=%p",
                 (void*)game::Live_IsInSystemlinkLobby, (void*)addr);

        // --- Live_IsUserSignedInToDemonware
        // Now handled in auth.cpp via utils::hook::detour (returns true with the
        // correct native signature). The old utils::hook::jump(Lua_ReturnTrue) that
        // lived here was removed: it would double-hook the same function AND had a
        // signature mismatch (Lua_ReturnTrue expects lua_State*, the native check
        // takes a controller index). Lua_ReturnTrue stays for the luaL_openlib Lua
        // binding override in hooks.cpp.
    }
}
