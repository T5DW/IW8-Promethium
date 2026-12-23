#pragma once
#include "game.hpp"

namespace patches
{
    // lua_pushboolean(L, b): thin wrapper over the resolved game function.
    void lua_pushboolean(iw8::lua_State* L, int b);

    // A Lua C-function that always pushes `true` and reports one return value.
    // Register it in place of a menu gate (e.g. Live_IsUserSignedInToDW) so the
    // frontend treats the check as satisfied.
    int __fastcall Lua_ReturnTrue(iw8::lua_State* L);

    // Apply the direct in-memory patches (currently: Live_IsInSystemlinkLobby).
    void patches();
}
