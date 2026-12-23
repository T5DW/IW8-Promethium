// game.cpp - resolve all pointers for v1.42.1.10125479 via signature scan.
#include "game.hpp"
#include "log.hpp"
#include <cstring>

namespace game
{
    // disp: operand-relative data sig. instrLen = total instruction length,
    // dispOff = offset of the int32 displacement within the instruction.
    template <typename T>
    static T resolve_data(const char* sig, int dispOff, int instrLen, int& fails, const char* name)
    {
        std::uint8_t* at = mem::scan(sig);
        if (!at) { LOG("sig FAIL (data): %s", name); ++fails; return nullptr; }
        return reinterpret_cast<T>(mem::rip(at, dispOff, instrLen));
    }

    template <typename T>
    static T resolve_call(const char* sig, int& fails, const char* name)
    {
        std::uint8_t* at = mem::scan(sig);
        if (!at) { LOG("sig FAIL (call): %s", name); ++fails; return nullptr; }
        return reinterpret_cast<T>(mem::rip_call(at));
    }

    template <typename T>
    static T resolve_func(const char* sig, int& fails, const char* name)
    {
        std::uint8_t* at = mem::scan(sig);
        if (!at) { LOG("sig FAIL (func): %s", name); ++fails; return nullptr; }
        return reinterpret_cast<T>(at);
    }

    // Follow a rip-relative field: `base + dispOff` holds an int32 displacement,
    // and the instruction ends right after it (the common case for a rip data
    // access or an E8/E9 whose rel32 is its last 4 bytes).
    static std::uint8_t* rel(std::uint8_t* base, int dispOff)
    {
        return base + dispOff + 4 + *reinterpret_cast<std::int32_t*>(base + dispOff);
    }

    static void resolve_gsc(int& f);
    static void resolve_offline_extras(int& f);
    static void resolve_auth(int& f);

    int resolve()
    {
        int f = 0;

        // --- functions reached through a nearby CALL (E8) ------------------
        Dvar_RegisterBool  = resolve_call<Dvar_RegisterBool_t>(
            "E8 ? ? ? ? 48 8B F0 F6 46", f, "Dvar_RegisterBool");
        Dvar_FindVarByName = resolve_call<Dvar_FindVarByName_t>(
            "E8 ? ? ? ? 48 8B CB 48 63 50", f, "Dvar_FindVarByName");
        CL_GetSignInState  = resolve_call<CL_GetSignInState_t>(
            "E8 ? ? ? ? 85 C0 7F ? 8B CB", f, "CL_GetLocalClientSignInState");
        Live_IsSignedInDW  = resolve_call<Live_IsSignedInDW_t>(
            "E8 ? ? ? ? 84 C0 74 ? 4C 8D 43 ? 8B D7", f, "Live_IsUserSignedInToDemonware");
        lua_pushboolean    = resolve_call<lua_pushboolean_t>(
            "E8 ? ? ? ? EB ? 85 D2 78", f, "lua_pushboolean");

        // --- functions whose own prologue is the sig ----------------------
        dwGetLogOnStatus   = resolve_func<dwGetLogOnStatus_t>(
            "40 53 48 83 EC ? 48 63 C1 BA ? ? ? ? 48 69 D8", f, "dwGetLogOnStatus");
        Unk_IsSignedInBnet = resolve_func<Unk_IsSignedInBnet_t>(
            "40 53 48 83 EC ? 48 8B DA E8 ? ? ? ? 83 38 ? 75 ? E8 ? ? ? ? 84 C0", f, "Unk_IsUserSignedInToBnet");
        luaL_openlib       = resolve_func<luaL_openlib_t>(
            "48 89 5C 24 ? 55 56 41 56 48 83 EC ? 48 8B 41", f, "luaL_openlib");
        R_EndFrame         = resolve_func<R_EndFrame_t>(
            "48 83 EC ? E8 ? ? ? ? 48 8B 15 ? ? ? ? 45 33 D2", f, "R_EndFrame");
        LUI_OpenMenu       = resolve_func<LUI_OpenMenu_t>(
            "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 41 8B F1 41 8B D8", f, "LUI_OpenMenu");

        // --- data globals (RIP-relative operands) -------------------------
        // `cmp dword/byte [rip+disp32], imm8` is 7 bytes total: opcode(2) + disp32(4)
        // + imm8(1). The rip anchor is the END of the instruction, so instrLen = 7.
        // (The displacement operand itself is at offset 2.)
        g_signInState     = resolve_data<int*>(
            "83 3D ? ? ? ? ? 7E ? 33 C9", 2, 7, f, "Unk_SignInState");
        g_contentEnumDone = resolve_data<bool*>(
            "80 3D ? ? ? ? ? 74 ? 48 89 7C 24", 2, 7, f, "s_isContentEnumerationFinished");
        g_bnet            = resolve_data<iw8::BNetClass*>(
            "83 3D ? ? ? ? ? 74 ? B8 ? ? ? ? C3", 2, 7, f, "Unk_BNetClass");

        // xenonUserData.m_guardedUserData[0].xuid (1.42 / 1.44 / 1.46).
        // 1.42: hit RVA 0x5B6922A -> 0x1A9B6888
        unk_XUIDCheck1    = resolve_data<std::uint64_t*>(
            "48 8D 1D ? ? ? ? 40 88 35", 3, 7, f, "Unk_XUIDCheck1");

        // 1.42: hit RVA 0x321FA77 -> 0x16990D40
        s_presenceData    = resolve_data<iw8::LocalUserPresenceData(*)[8]>(
            "48 8D 05 ? ? ? ? 4C 8D 05 ? ? ? ? 48 39 08 74 ? FF C2 48 05",
            3, 7, f, "s_presenceData");

        // Unk_XUIDCheck2 is 1.20 replay only. Its sig
        //   48 8D 0D ? ? ? ? E8 ? ? ? ? 4C 8D 0D ? ? ? ? 48 89 44 24
        // does match once on 1.42 (RVA 0x2962245), but lands on an encrypted "%d"
        // format string (0x8FA4744), not an XUID. Do not write to it: leave null.

        resolve_gsc(f);
        resolve_offline_extras(f);
        resolve_auth(f);

        LOG("resolve complete, %d sig failure(s)", f);
        return f;
    }

    // Everything on the GSC fastfile-loader path comes off ONE master sig: the
    // prologue of Load_ScriptFile. Every function it calls and every "var" global
    // it uses sits at a fixed displacement inside it (offsets verified against the
    // 1.42 dump), so one scan resolves the whole set.
    static void resolve_gsc(int& f)
    {
        // The tail "E8 ???? 48 8B 15" (call DB_PatchMem_PushAsset; mov rdx, varScriptFile)
        // is needed to make this unique: the shorter prologue matches one other fn.
        auto* M = mem::scan(
            "48 89 5C 24 08 57 48 83 EC 20 48 8B 15 ? ? ? ? 8B D9 B9 34 00 00 00 "
            "E8 ? ? ? ? 48 8B 15");
        if (!M) { LOG("sig FAIL: Load_ScriptFile (GSC set unresolved)"); ++f; return; }

        Load_ScriptFile       = reinterpret_cast<Load_ScriptFile_t>(M);
        varScriptFile         = reinterpret_cast<iw8::ScriptFile**>(rel(M, 0x0D));
        DB_PatchMem_PushAsset = reinterpret_cast<DB_PatchMem_PushAsset_t>(rel(M, 0x19));
        Load_Stream           = reinterpret_cast<Load_Stream_t>(rel(M, 0x2D));
        DB_PushStreamPos      = reinterpret_cast<DB_PushStreamPos_t>(rel(M, 0x37));
        varXString            = reinterpret_cast<char**>(rel(M, 0x4A));
        Load_XString          = reinterpret_cast<Load_XString_t>(rel(M, 0x56));
        varConstChar          = reinterpret_cast<char**>(rel(M, 0x7C));
        DB_PopStreamPos       = reinterpret_cast<DB_PopStreamPos_t>(rel(M, 0xAA));
        varbyte               = reinterpret_cast<char**>(rel(M, 0xC9));
        DB_PatchMem_PopAsset  = reinterpret_cast<DB_PatchMem_PopAsset_t>(rel(M, 0x10B));

        // g_streamPos and DB_ReadXFile live inside Load_Stream.
        auto* LS = reinterpret_cast<std::uint8_t*>(Load_Stream);
        g_streamPosGlob_pos   = reinterpret_cast<char**>(rel(LS, 0x2B));
        DB_ReadXFile          = reinterpret_cast<DB_ReadXFile_t>(rel(LS, 0x39));

        // ProcessScriptFile has its own prologue sig.
        ProcessScriptFile = resolve_func<ProcessScriptFile_t>(
            "48 89 5C 24 ? 48 89 74 24 ? 55 57 41 54 41 56 41 57 48 8B EC 48 83 EC ? 8B 5A",
            f, "ProcessScriptFile");

        scriptMemory = resolve_data<std::uint8_t*>(                             // 0x14E45A20
            "8B 05 ? ? ? ? C1 E0 10 89 01 48 8B 05 ? ? ? ? C3", 2, 6, f, "scriptMemory");
        ProcessScript = resolve_func<ProcessScript_t>( // 0x306eed0
            "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48 8B F9 48 8B DA B9 34 00 00 00 44 8D 41 CD E8", f, "ProcessScript");
        Scr_BeginLoadScripts = resolve_func<Scr_BeginLoadScripts_t>( // 0x3063c90
            "48 89 5C 24 08 48 89 74 24 18 57 48 83 EC 20 0F B6 DA 48 8B F9 E8 ? ? ? ? 48 8B CF C6 87 ? ? 00 00 01", f, "Scr_BeginLoadScripts");
        Scr_EndLoadScripts = resolve_func<Scr_EndLoadScripts_t>( // 0x3063eb0
            "48 89 5C 24 08 57 48 83 EC 20 48 8B F9 E8 ? ? ? ? 48 8B CF E8 ? ? ? ? B9 02 00 00 00 E8 ? ? ? ? 66 C7 87", f, "Scr_EndLoadScripts");
        Scr_LoadScript = resolve_func<Scr_LoadScript_t>( // 0x3064300
            "48 89 5C 24 08 57 48 83 EC 40 48 8B DA 48 8B F9 BA E0 2E 00 00 48 8D 4C 24 30 E8", f, "Scr_LoadScript");
        Scr_GetFunctionHandle = resolve_func<Scr_GetFunctionHandle_t>( // 0x3064150
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 30 41 8B E8 48 8B D9 E8 ? ? ? ? 8B 93 64 0C 00 00", f, "Scr_GetFunctionHandle");
        Scr_ExecThread = resolve_func<Scr_ExecThread_t>( // 0x3070210
            "48 83 EC 48 33 C0 45 8B C8 44 8B 81 FC 34 00 00", f, "Scr_ExecThread");
        Scr_FreeThread = resolve_func<Scr_FreeThread_t>( // 0x30708e0
            "48 89 5C 24 08 57 48 83 EC 20 48 8B F9 8B DA 0F B6 89 E8 5F 02 00 E8 ? ? ? ? 8B D3", f, "Scr_FreeThread");
        G_Spawn_LoadStructs = resolve_func<G_Spawn_LoadStructs_t>( // 0x2832d10
            "48 89 5C 24 10 57 48 83 EC 20 48 8B 1D ? ? ? ? E8 ? ? ? ? 8B 53 08 45 33 C0", f, "G_Spawn_LoadStructs");
        MP_LoadScripts = resolve_func<MP_LoadScripts_t>( // 0x2e09760
            "48 89 5C 24 18 48 89 6C 24 20 56 57 41 57 B8 B0 77 00 00 E8", f, "MP_LoadScripts");
        if (G_Spawn_LoadStructs)
            ScriptContext_Server = reinterpret_cast<ScriptContext_Server_t>(rel(reinterpret_cast<std::uint8_t*>(G_Spawn_LoadStructs), 18)); // 0x2F74C90
        ScriptMemory_Take = resolve_func<ScriptMemory_Take_t>(                  // 0x2D1A790
            "48 89 5C 24 18 48 89 6C 24 20 57 48 81 B9 A8 78 00 00 88 07 00 00 48 8B E9", f, "ScriptMemory_Take");
    }

    // Live_IsInSystemlinkLobby has no stable body sig on a clean build (mods patch
    // its prologue), so resolve it through a unique CALL site: the sig ends on the
    // E8 that calls it.
    static void resolve_offline_extras(int& f)
    {
        auto* at = mem::scan(
            "5D E9 ? ? ? ? CC CC CC CC CC CC 48 89 5C 24 10 48 89 6C 24 18 "
            "48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 83 EC 20 E8 ? ? ? ?");
        if (!at) { LOG("sig FAIL: Live_IsInSystemlinkLobby"); ++f; Live_IsInSystemlinkLobby = nullptr; return; }
        std::uint8_t* call = at + 40;            // the trailing E8
        Live_IsInSystemlinkLobby = mem::rip_call(call);
    }

    // Everything auth.cpp needs. RVAs are 1.42 (all checked against the dump).
    static void resolve_auth(int& f)
    {
        BattleNet_BeginAuth = resolve_func<BattleNet_BeginAuth_t>(              // 0x3C9CE20
            "40 53 48 83 EC 50 48 8B 05 ? ? ? ? 48 33 C4 48 89 44 24 48 83 39 00", f, "BattleNet_BeginAuth");
        Bnet_OnDisconnect = resolve_func<Bnet_OnDisconnect_t>(                  // 0x3CA29E0
            "40 53 48 83 EC 20 8B D9 89 0D ? ? ? ? E8 ? ? ? ? 8B D3 48 8B C8 48 83 C4 20 5B E9", f, "Bnet_OnDisconnect");
        Live_SetUserName = resolve_func<Live_SetUserName_t>(                    // 0x32200D0
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 83 EC 20 48 63 C1",
            f, "Live_SetUserName");
        Live_SetUserXUID = resolve_func<Live_SetUserXUID_t>(                    // 0x3220620
            "48 89 5C 24 08 48 89 6C 24 18 48 89 74 24 20 48 89 54 24 10 57 48 83 EC 20 48 63 F1",
            f, "Live_SetUserXUID");
        GamerProfile_LogInProfile = resolve_func<GamerProfile_LogInProfile_t>(  // 0x390C3B0
            "48 89 5C 24 18 48 89 6C 24 20 56 48 81 EC 80 00 00 00", f, "GamerProfile_LogInProfile");
        LoadSavedAchievements = resolve_func<LoadSavedAchievements_t>(          // 0x1E6A870
            "40 55 53 57 48 8D 6C 24 B9 48 81 EC C0 00 00 00 48 8B 05 ? ? ? ? 48 33 C4 48 89 45 2F",
            f, "LoadSavedAchievements");
        LiveStorage_StatsInit = resolve_func<LiveStorage_StatsInit_t>(          // 0x2EAD460
            "44 89 4C 24 20 44 88 44 24 18 88 54 24 10 89 4C 24 08 55 53 56 57 41 54 41 55 41 56 41 57 "
            "48 8D 6C 24 E1 48 81 EC C8 00 00 00 48 8D 0D ? ? ? ? E8", f, "LiveStorage_StatsInit");
        LiveStorage_WriteOnlineStats = resolve_func<LiveStorage_WriteOnlineStats_t>( // 0x2EB4F30
            "89 4C 24 08 48 83 EC 58 48 63 44 24 60 48 69 C0 EC 38 03 00 48 8D 0D", f, "LiveStorage_WriteOnlineStats");
        if (LiveStorage_StatsInit)                                              // 0x6094730
            DDL_LoadAsset = reinterpret_cast<DDL_LoadAsset_t>(
                rel(reinterpret_cast<std::uint8_t*>(LiveStorage_StatsInit), 0x32));
        Dvar_SetBool = resolve_func<Dvar_SetBool_t>(                            // 0x31FC670
            "48 8B C4 48 83 EC 68 80 79 09 00", f, "Dvar_SetBool");
        Dvar_SetFromString = resolve_func<Dvar_SetFromString_t>(                // 0x31FD490
            "40 53 55 48 81 EC B8 04 00 00 48 8B 05 ? ? ? ? 48 33 C4 48 89 84 24 80 04 00 00 41 8B E8 48 8B D9 4C 8B",
            f, "Dvar_SetFromString");

        // Sys_IsMainThread, through the call the dvar setter makes.             0x153084A0
        if (auto* at = mem::scan("E8 ? ? ? ? 84 C0 74 ? F7 43 04 00 12 00 00"))
        {
            auto* fn = mem::rip_call(at);
            if (fn[4] == 0xFF && fn[10] == 0x3B && fn[11] == 0x05) mainThreadId = reinterpret_cast<DWORD*>(rel(fn, 12));
        }
        if (!mainThreadId) { LOG("sig FAIL: mainThreadId"); ++f; }

        // Dvar_FindVarByName ends in a jump to the lookup-by-hash function, which touches
        // every part of the registry.                                            0x31F5570
        if (Dvar_FindVarByName && reinterpret_cast<std::uint8_t*>(Dvar_FindVarByName)[0x0F] == 0xE9)
        {
            auto* L = rel(reinterpret_cast<std::uint8_t*>(Dvar_FindVarByName), 0x10);
            if (std::memcmp(L + 0x08, "\xF0\xFF\x05", 3) == 0 && std::memcmp(L + 0x0F, "\x8B\x05", 2) == 0 &&
                std::memcmp(L + 0x56, "\x48\x8D\x0D", 3) == 0 && std::memcmp(L + 0x66, "\x4C\x8D\x05", 3) == 0)
            {
                dvarRegistry.readers = reinterpret_cast<volatile LONG*>(rel(L, 0x0B));  // 0x1660B2F8
                dvarRegistry.writer  = reinterpret_cast<volatile LONG*>(rel(L, 0x11));  // 0x1660B2FC
                dvarRegistry.buckets = reinterpret_cast<std::uint16_t*>(rel(L, 0x59));  // 0x16713490
                dvarRegistry.pool    = reinterpret_cast<iw8::dvar_t*>(rel(L, 0x69));    // 0x16619DD0
            }
        }
        if (!dvarRegistry.pool) { LOG("sig FAIL: dvar registry"); ++f; }

        xblive_loggedin = resolve_data<iw8::dvar_t**>(                          // 0x16AAB148
            "48 8B 0D ? ? ? ? B2 01 E8 ? ? ? ? 8B CB", 3, 7, f, "xblive_loggedin");
        LUI_luaVM = resolve_data<void**>(                                       // 0x1956A948
            "48 8B 05 ? ? ? ? 45 33 C0 44 8B 4C 24 ? 48 89 44 24 ? 48 8B 5C 24", 3, 7, f, "LUI_luaVM");
        g_keyCatchers = reinterpret_cast<int*>(resolve_data<std::uint8_t*>(     // 0x16B30544
            "48 8D 05 ? ? ? ? 21 14 01 C3", 3, 7, f, "keyCatchers"));

        // statsFetched, with the error code in the int just before it.           0x150E4D2C
        if (auto* fetched = resolve_data<std::uint8_t*>(
                "48 8D 05 ? ? ? ? 48 69 D1 D0 B0 01 00 4C 03 C2 41 0F B6 04 00 C3", 3, 7, f, "playerStats"))
            playerStats = reinterpret_cast<iw8::PlayerStatsTail*>(fetched - 4);

        // cmp byte ptr [imagebase + rax*4 + disp32], 0                           0x1518AE08
        if (auto* at = mem::scan("40 53 48 83 EC 20 48 63 D9 8B CB E8 ? ? ? ? 84 C0 75 ? 48 8D 04 5B 48 8B CB "
                                 "48 8D 15 ? ? ? ? 80 BC 82 ? ? ? ? 00 74 ? 48 69 C1 EC 38 03 00"))
            challengeRefresh = reinterpret_cast<iw8::ChallengeRefreshFlags*>(
                mem::g_base + *reinterpret_cast<std::uint32_t*>(at + 37));
        else { LOG("sig FAIL: challengeRefresh"); ++f; }

        // Com_Error(code, fmt, ...) is a thin wrapper that looks like many others, so
        // reach it through the call LiveStorage_StatsInit makes when a DDL is missing.
        if (LiveStorage_StatsInit)
        {
            auto* wrapper = rel(reinterpret_cast<std::uint8_t*>(LiveStorage_StatsInit), 0x4F); // 0x2EC29A0
            if (wrapper[0x18] == 0xE8)
                Com_ErrorInternal = reinterpret_cast<Com_ErrorInternal_t>(rel(wrapper, 0x19)); // 0x2EC2610
        }
        if (!Com_ErrorInternal) { LOG("sig FAIL: Com_Error"); ++f; }

        // One of the inlined Cbuf_AddText copies: gives the lock pair and buffer.
        if (auto* at = mem::scan("40 53 48 83 EC 20 B9 23 00 00 00 E8 ? ? ? ? 48 8D 0D ? ? ? ? E8 ? ? ? ? 48 63 15"))
        {
            Sys_EnterCriticalSection = reinterpret_cast<Sys_CriticalSection_t>(rel(at, 12)); // 0x3214E30
            Sys_LeaveCriticalSection = reinterpret_cast<Sys_CriticalSection_t>(rel(at, 0x9B)); // 0x3214F30
            cmd_text = reinterpret_cast<iw8::CmdText*>(rel(at, 31) - 0x0C);                  // 0x14FFD3D0
            cmd_functions = reinterpret_cast<iw8::CmdFunction**>(cmd_text + 1);              // 0x14FFD3E0
        }
        else { LOG("sig FAIL: Cbuf"); ++f; }
    }

    void Cbuf_AddText(const char* text)
    {
        if (!cmd_text || !Sys_EnterCriticalSection || !Sys_LeaveCriticalSection) return;
        constexpr int CRITSECT_CBUF = 0x23;
        const int len = static_cast<int>(std::strlen(text));
        Sys_EnterCriticalSection(CRITSECT_CBUF);
        const bool ok = cmd_text->data && cmd_text->cursize + len < cmd_text->maxsize;
        if (ok)
        {
            std::memcpy(cmd_text->data + cmd_text->cursize, text, len + 1);
            cmd_text->cursize += len;
        }
        Sys_LeaveCriticalSection(CRITSECT_CBUF);
        if (!ok) LOG("Cbuf_AddText: no room / not ready");
    }
}
