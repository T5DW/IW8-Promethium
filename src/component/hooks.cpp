// hooks.cpp - the actual offline-menu + local-sign-in logic for 1.42.
// Mirrors iw8-mod's behaviour, rebuilt standalone.
#include "game.hpp"
#include "patches.hpp"
#include "auth.hpp"
#include "script.h"
#include "bots.hpp"
#include "input_block.hpp"
#include "overlay/overlay.hpp"
#include "utils/hook.hpp"
#include "log.hpp"
#include <MinHook.h>
#include <cstring>
#include <cstdint>

using namespace game;

// ---------------------------------------------------------------------------
// 1) Dvar default swap. The game registers its dvars with Dvar_RegisterBool;
//    we flip the defaults for the ones that gate the offline/LAN menus as each
//    one is registered. Names are the obfuscated 1.42 names (verified).
// ---------------------------------------------------------------------------
struct DvarPatch { const char* obf; bool value; };
static const DvarPatch k_dvarPatches[] = {
    { "LSTQOKLTRN", true  }, // force_offline_menus
    { "MPSSOTQQPM", true  }, // force_offline_enabled
    { "LPNMMPKRL",  true  }, // com_lan_lobby_enabled
    { "LTOQRQMMLQ", true  }, // online_lan_cross_play
    { "LMMRONPQMO", false }, // lui_force_online_menus
    { "MTSTMKPMRM", false }, // ui_onlineRequired
    { "RLSPOOTTT",  false }, // com_checkIfGameModeInstalled
    { "LSPSKLPNQT", true  }, // lui_wz_tutorial_optional
    { "LNTOKPTKS",  false }, // lui_cod_points_enabled
};
static const char* k_systemlink = "LPSPMQSNPQ"; // systemlink dvar

static Dvar_RegisterBool_t o_Dvar_RegisterBool = nullptr;
static iw8::dvar_t* __fastcall hk_Dvar_RegisterBool(const char* name, bool value,
                                                    std::uint32_t flags, const char* desc)
{
    bool v = value;
    std::uint32_t fl = flags;
    if (name)
    {
        for (const auto& p : k_dvarPatches)
            if (std::strcmp(name, p.obf) == 0) { v = p.value; LOG("dvar %s -> %d", p.obf, (int)p.value); }
        if (std::strcmp(name, k_systemlink) == 0) { fl = 0x80; LOG("dvar systemlink flags -> 0x80"); }
    }
    return o_Dvar_RegisterBool(name, v, fl, desc);
}

// ---------------------------------------------------------------------------
// 2) Local sign-in / online status checks now live in auth.cpp (component/auth
//    port): CL_GetLocalClientSignInState, dwGetLogOnStatus,
//    Live_IsUserSignedInToDemonware and Unk_IsUserSignedInToBnet are hooked there
//    via utils::hook::detour.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// 3) Lua menu gates. luaL_openlib registers tables of {name, func}; we swap the
//    func pointers for the gate calls so they return true/connected.
// ---------------------------------------------------------------------------
struct LuaOverride { const char* obf; int(__fastcall* fn)(iw8::lua_State*); };

static int __fastcall lua_ret_true(iw8::lua_State* L)      { lua_pushboolean(L, 1); return 1; }

static int __fastcall lua_offline_data_fetched(iw8::lua_State* L)
{
    const bool ready = auth::stats_ready();
    static int last = -1;
    if (last != (int)ready) { last = ready; LOG("menu asked OfflineDataFetched -> %s", ready ? "yes" : "not yet"); }
    lua_pushboolean(L, ready);
    return 1;
}

// Engine.* + Fences.* gate names (obfuscated, 1.42).
static const LuaOverride k_luaOverrides[] = {
    { "JBIHDJBH",   lua_ret_true }, // IsBattleNetAuthReady
    { "BJGAADIDFH", lua_ret_true }, // IsBattleNetLanOnly
    { "DHEJECBEE",  lua_ret_true }, // IsConnectedToGameServer
    { "CEGDBDIIIE", lua_ret_true }, // IsGameModeAllowed
    { "DBEGJIECGB", lua_ret_true }, // IsGameModeAvailable
    { "CFHBIHABCB", lua_ret_true }, // IsPremiumPlayer
    { "ECFHDAEIDA", lua_ret_true }, // IsPremiumPlayerReady
    { "CJJAFGIFAC", patches::Lua_ReturnTrue }, // IsUserSignedInToDemonware
    // Fences.OfflineDataFetched is stubbed out on 1.42 (returns nothing), so without
    // this the offline menu waits on it forever.
    { "BGCHCGICDB", lua_offline_data_fetched },
};

static luaL_openlib_t o_luaL_openlib = nullptr;
static void __fastcall hk_luaL_openlib(iw8::lua_State* L, const char* libname,
                                       const iw8::luaL_Reg* l, std::uint32_t nup)
{
    if (libname && l)
    {
        for (iw8::luaL_Reg* r = const_cast<iw8::luaL_Reg*>(l); r && r->name; ++r)
            for (const auto& ov : k_luaOverrides)
                if (std::strcmp(r->name, ov.obf) == 0)
                {
                    // These tables live in .rdata (read-only): unprotect to write.
                    utils::hook::set(&r->func, ov.fn);
                    LOG("lua override %s.%s", libname, r->name);
                }
    }
    o_luaL_openlib(L, libname, l, nup);
}

// ---------------------------------------------------------------------------
// 4) Per-frame work. The auth patch itself lives in auth::run_frame() (port of
//    the iw8-mod scheduler::pipeline::renderer loop); we drive it from here.
// ---------------------------------------------------------------------------
static R_EndFrame_t o_R_EndFrame = nullptr;
static void __fastcall hk_R_EndFrame()
{
    auth::run_frame();
    overlay::install();       // hooks DX12 the first time, then watches for `
    overlay::apply_pending(); // console commands, if this is the main thread

    // Keep Live_IsInSystemlinkLobby in sync with the systemlink dvar each frame,
    // the same way the reference mod does, in case the menus flip it.
    if (Dvar_FindVarByName)
    {
        iw8::dvar_t* sl = Dvar_FindVarByName(k_systemlink);
        if (sl)
        {
            static bool was = false;
            bool is = sl->enabled;
            if (is != was) { LOG("systemlink = %s", is ? "yes" : "no"); was = is; }
        }
    }

    o_R_EndFrame();
}

// ---------------------------------------------------------------------------
namespace hooks
{
    static bool install_one(void* target, void* detour, void** orig, const char* name)
    {
        if (!target) { LOG("skip hook (null target): %s", name); return false; }
        if (MH_CreateHook(target, detour, orig) != MH_OK) { LOG("MH_CreateHook FAIL: %s", name); return false; }
        if (MH_EnableHook(target) != MH_OK)               { LOG("MH_EnableHook FAIL: %s", name); return false; }
        LOG("hooked %s @ %p", name, target);
        return true;
    }

    void install()
    {
        MH_Initialize();

        install_one((void*)Dvar_RegisterBool, (void*)hk_Dvar_RegisterBool,
                    (void**)&o_Dvar_RegisterBool, "Dvar_RegisterBool");
        install_one((void*)luaL_openlib, (void*)hk_luaL_openlib,
                    (void**)&o_luaL_openlib, "luaL_openlib");
        install_one((void*)R_EndFrame, (void*)hk_R_EndFrame,
                    (void**)&o_R_EndFrame, "R_EndFrame");

        // Sign-in / online-status detours (component/auth port).
        auth::install();

        // Custom script compiling, loading and dumping.
        script::install();

        // addbot() works in offline and LAN matches.
        bots::install();

        // No key, click or gamepad press reaches the menus while the console is open.
        input_block::install();

        // Direct in-memory patches (systemlink, etc.)
        patches::patches();
    }
}
