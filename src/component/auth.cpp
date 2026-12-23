// auth.cpp - offline sign-in for 1.42.
//
// Flow: the game calls BattleNet_BeginAuth(bnet) every frame and does nothing while
// bnet->m_State is non-zero. We take the first call, fill in the user, profile and
// dvars, and set m_State = 2 so real Battle.net auth never starts.
//
// Staying signed in: when the Battle.net client can't connect it calls
// Bnet_OnDisconnect, which forces m_State = 3. Right after BattleNet_BeginAuth returns,
// the same frame function signs the user out and wipes the stats if m_State != 2. So
// the callback is blocked, and the BeginAuth hook stays on (the pasted code removes it
// after one call) to sign back in before that check ever sees a bad state.
//
// Differences from the pasted code, all because of 1.42:
//   * dvars are set by hidden name through Dvar_SetBool (see dvars.hpp).
//   * username / XUID go through the game's own setters, which also update the name
//     hash, XUID string, etc.
//   * LiveStorage_StatsInit raises a fatal error if the playerdata DDLs aren't loaded
//     yet, so it waits for them instead of running on the first call.
#include "auth.hpp"
#include "game.hpp"
#include "settings.hpp"
#include "dvars.hpp"
#include "crashlog.hpp"
#include "overlay/overlay.hpp"
#include "utils/hook.hpp"
#include "log.hpp"
#include <windows.h>
#include <thread>

namespace auth
{
    namespace
    {
        utils::hook::detour BattleNet_BeginAuth;
        utils::hook::detour bnet_on_disconnect_hook;
        utils::hook::detour write_online_stats_hook;
        utils::hook::detour dw_get_log_on_status_hook;
        utils::hook::detour live_is_user_signed_in_to_demonware_hook;
        utils::hook::detour unk_is_user_signed_in_to_bnet_hook;

        bool g_authDone  = false;
        bool g_statsDone = false;
        bool g_fallback  = false; // the game never called BattleNet_BeginAuth

        iw8::XenonUserData* user_data() { return reinterpret_cast<iw8::XenonUserData*>(game::g_signInState); }

        // ---- dvars -------------------------------------------------------
        void set_dvar(iw8::dvar_t* dvar, const char* label, bool value)
        {
            if (!dvar || !game::Dvar_SetBool) { LOG("auth: dvar %s not available", label); return; }
            const auto flags = dvar->flags;
            dvar->flags = flags & ~iw8::DVAR_NOWRITE;
            game::Dvar_SetBool(dvar, value);
            dvar->flags = flags | (dvar->flags & ~iw8::DVAR_NOWRITE);
            LOG("auth: %s = %d%s", label, dvar->enabled, dvar->enabled == value ? "" : "  (did not stick!)");
        }

        void Set_Dvars()
        {
            static const struct { const char* name; const char* label; bool value; } dvars[] = {
                { "MPSSOTQQPM", "force_offline_enabled",        true  },
                { "LSTQOKLTRN", "force_offline_menus",          true  },
                { "LMMRONPQMO", "lui_force_online_menus",       false },
                { "LPNMMPKRL",  "com_lan_lobby_enabled",        true  },
                { "RLSPOOTTT",  "com_checkIfGameModeInstalled", false },
                { "LSPSKLPNQT", "lui_wz_tutorial_optional",     true  },
                { "MTSTMKPMRM", "ui_onlineRequired",            false },
                { "LPSPMQSNPQ", "systemlink",                   true  },
                { "LNTOKPTKS",  "lui_cod_points_enabled",       false },
                { "LSSRRSMNMR", "lui_dev_features_enabled",     true  },
                { "LNKTTMTOMR", "lui_tournament_allow_warzone_players", true },
                { "LOTLLTTRTO", "online_cloud_files_sync",      false },
                { "NLPSQMQRTP", "cl_textchatenabled",           true  },
            };
            if (game::Dvar_FindVarByName)
                for (const auto& d : dvars)
                    set_dvar(game::Dvar_FindVarByName(d.name), d.label, d.value);
            if (game::xblive_loggedin)
                set_dvar(*game::xblive_loggedin, "xblive_loggedin", true);

            if (auto* d = dvars::find("ui_serverFrameDuration")) dvars::set(d, "16");
            // Not on 1.42: disableDLC, checkReleaseDLC, bypassDLCCheck, com_force_premium.
            game::Cbuf_AddText("set scr_br_vista_mushroom_cloud 1;set scr_br_vista_storm_cloud 1\n");
        }

        // ---- user --------------------------------------------------------
        void Assign_UsernameAndXUID(const char* username, std::uint64_t xuid)
        {
            if (game::Live_SetUserXUID) game::Live_SetUserXUID(0, xuid);
            if (game::Live_SetUserName) game::Live_SetUserName(0, username);
            if (game::g_signInState)    user_data()->signinState = 2;
        }

        // ---- stats -------------------------------------------------------
        bool ddls_loaded()
        {
            if (!game::DDL_LoadAsset || !game::LUI_luaVM || !*game::LUI_luaVM) return false;
            // Exactly the set LiveStorage_StatsInit requires.
            for (const char* name : { "ddl/mp/playerdata.ddl", "ddl/mp/cpdata.ddl", "ddl/mp/commondata.ddl",
                                      "ddl/mp/rankedloadouts.ddl", "ddl/mp/privateloadouts.ddl",
                                      "ddl/mp/wzrankedloadouts.ddl", "ddl/mp/wzprivateloadouts.ddl",
                                      "ddl/mp/nongamedata.ddl" })
                if (!game::DDL_LoadAsset(name)) return false;
            return true;
        }

        void Handle_DDL()
        {
            if (!game::playerStats || !game::LiveStorage_StatsInit) return;
            if (g_statsDone)
            {
                // A failed online stats read clears this flag but leaves the data alone.
                if (!game::playerStats->statsFetched || game::playerStats->validatedStatsData)
                {
                    game::playerStats->validatedStatsData = 0;
                    game::playerStats->statsFetched       = true;
                    static int logged = 0;
                    if (logged++ < 5) LOG("auth: game cleared the stats flag, restored it");
                }
                return;
            }
            if (!ddls_loaded()) return;
            g_statsDone = true;

            game::playerStats->statsFetched       = true; // crucial for online stats
            game::playerStats->validatedStatsData = 0;
            game::playerStats->onlineStatWritePending = false;
            // allowSavingProgress: no 1.42 equivalent found. Uploads are blocked
            // outright by write_online_stats_stub instead.
            if (game::challengeRefresh) *game::challengeRefresh = {};
            game::LiveStorage_StatsInit(0, true, false, iw8::STATS_ONLINE);
            LOG("auth: stats initialised");
        }

        // ---- key catchers ------------------------------------------------
        // Off by default. Nothing in this DLL blocks input during the intro, so there
        // is nothing to restore, and writing orig (0) 8 seconds in would take keyboard
        // and mouse focus away from whatever menu is open.
        constexpr bool k_restoreKeyCatchers = false;
        int orig = 0;
        void Handle_KeyCatchers()
        {
            if (!k_restoreKeyCatchers || !game::g_keyCatchers) return;
            std::thread([] { Sleep(8000); game::keyCatchers() = orig; }).detach();
        }

        // ---- the hook ----------------------------------------------------
        void do_auth(iw8::BNetClass* bnet)
        {
            g_authDone = true;
            LOG("auth: begin (sign-in state was %d, bnet state was %d)",
                game::g_signInState ? *game::g_signInState : -1, bnet->m_State);
            Handle_KeyCatchers();
            settings::load();
            Set_Dvars();
            Assign_UsernameAndXUID(settings::my_settings.username.c_str(), settings::my_settings.xuid);

            bnet->m_State        = 2;
            bnet->m_FinishedAuth = true;
            bnet->m_Var3         = 0x795230F0; // PremiumVar1
            bnet->m_Var5         = 0;          // PremiumVar3
            bnet->m_Var4         = 31;         // PremiumVar2

            if (game::GamerProfile_LogInProfile) game::GamerProfile_LogInProfile(0);
            if (game::LoadSavedAchievements)     game::LoadSavedAchievements();
            LOG("auth: done");
        }

        void BattlenetAuth_BeginAuth(iw8::BNetClass* bnet)
        {
            const bool signedOut = bnet->m_State != 2 ||
                                   (game::g_signInState && *game::g_signInState != 2);
            if (!g_authDone || signedOut)
            {
                if (g_authDone) LOG("auth: got signed out, signing back in");
                g_statsDone = false; // signing out wipes the stats
                do_auth(bnet);
            }
            Handle_DDL();
            overlay::apply_pending(); // always the main thread here
            BattleNet_BeginAuth.invoke<void>(bnet); // returns immediately: state is 2
        }

        // The game uploads stats whenever they change and Demonware looks signed in,
        // which our hook says it always is. There is no server, and the upload code
        // crashes, so drop the request. Stats stay in memory for this session only.
        void write_online_stats_stub(int controller)
        {
            if (controller == 0 && game::playerStats) game::playerStats->onlineStatWritePending = false;
            static int logged = 0;
            if (logged++ < 5) LOG("auth: skipped online stats upload");
        }

        // Battle.net client lost / never got a connection. Expected offline.
        void bnet_on_disconnect_stub(int reason)
        {
            static int logged = 0;
            if (logged++ < 10) LOG("auth: ignored Battle.net disconnect (reason 0x%X)", reason);
        }

        iw8::DWOnlineStatus dw_get_log_on_status_stub(int) { return iw8::DWOnlineStatus::DW_LIVE_CONNECTED; }
        bool live_is_user_signed_in_to_demonware_stub(int) { return true; }
        bool unk_is_user_signed_in_to_bnet_stub()          { return true; }

        // Log whenever anything the menus depend on changes.
        void log_state()
        {
            struct State { int signin, bnet, finished, fetched, error, vm; } now{
                game::g_signInState ? *game::g_signInState : -1,
                game::g_bnet ? game::g_bnet->m_State : -1,
                game::g_bnet ? game::g_bnet->m_FinishedAuth : -1,
                game::playerStats ? game::playerStats->statsFetched : -1,
                game::playerStats ? game::playerStats->validatedStatsData : -1,
                game::LUI_luaVM && *game::LUI_luaVM };
            static State last{ -2, 0, 0, 0, 0, 0 };
            static int lines = 0;
            if (std::memcmp(&now, &last, sizeof(now)) == 0 || lines >= 100) return;
            last = now; ++lines;
            LOG("state: signin=%d bnet=%d finished=%d statsFetched=%d statsError=%d luaVM=%d",
                now.signin, now.bnet, now.finished, now.fetched, now.error, now.vm);
        }
    }

    bool stats_ready()
    {
        return g_statsDone && game::playerStats && game::playerStats->statsFetched;
    }

    void install()
    {
        const auto hook = [](utils::hook::detour& d, void* target, void* stub, const char* name) {
            if (!target) { LOG("skip hook (null target): %s", name); return; }
            d.create(target, stub);
            LOG("hooked %s @ %p", name, target);
        };
        hook(BattleNet_BeginAuth, (void*)game::BattleNet_BeginAuth, (void*)BattlenetAuth_BeginAuth, "BattleNet_BeginAuth");
        hook(bnet_on_disconnect_hook, (void*)game::Bnet_OnDisconnect, (void*)bnet_on_disconnect_stub, "Bnet_OnDisconnect");
        hook(write_online_stats_hook, (void*)game::LiveStorage_WriteOnlineStats, (void*)write_online_stats_stub, "LiveStorage_WriteOnlineStats");
        hook(dw_get_log_on_status_hook, (void*)game::dwGetLogOnStatus, (void*)dw_get_log_on_status_stub, "dwGetLogOnStatus");
        hook(live_is_user_signed_in_to_demonware_hook, (void*)game::Live_IsSignedInDW,
             (void*)live_is_user_signed_in_to_demonware_stub, "Live_IsUserSignedInToDemonware");
        hook(unk_is_user_signed_in_to_bnet_hook, (void*)game::Unk_IsSignedInBnet,
             (void*)unk_is_user_signed_in_to_bnet_stub, "Unk_IsUserSignedInToBnet");
    }

    void run_frame()
    {
        log_state();
        if (g_fallback && game::g_bnet) BattlenetAuth_BeginAuth(game::g_bnet);

        static bool finished = false;
        static int  frames   = 0;
        if (finished || frames++ < 500) return;
        finished = true;
        crashlog::move_to_front(); // the game has added its own handlers by now

        if (!g_authDone && game::g_bnet)
        {
            LOG("auth: game never called BattleNet_BeginAuth, running it now");
            g_fallback = true;
            do_auth(game::g_bnet);
        }

        // From the iw8-mod auth component.
        const std::uint64_t magic = 0x11CB1243B8D7C31E;
        const std::uint64_t xuid  = settings::my_settings.xuid;
        if (game::unk_XUIDCheck1) *game::unk_XUIDCheck1 = xuid;
        if (game::unk_XUIDCheck2) *game::unk_XUIDCheck2 = xuid; // null on 1.42
        if (game::s_presenceData)
            (*game::s_presenceData)[0].m_Current.m_CrossTitlePresenceData.m_PlatformID = magic | (xuid / 6);
        if (game::g_contentEnumDone) *game::g_contentEnumDone = true;
        if (game::Dvar_FindVarByName) set_dvar(game::Dvar_FindVarByName("NTTRLOPQKS"), "NTTRLOPQKS", false);
        LOG("auth: late patches applied");
    }
}
