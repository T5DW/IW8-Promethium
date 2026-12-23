// game.hpp - minimal IW8 (MW2019) types + resolved pointers for v1.42.1.10125479.
// Offsets/sigs verified against the 1.42 dump.
#pragma once
#include "mem.hpp"
#include <cstdint>
#include <windows.h>

// iw8-mod style address literal: write an address the way IDA shows it with the
// preferred base (0x140000000 + RVA), e.g. 0x14351C610_g, and it is rebased onto
// the module's real runtime load address.
inline std::uintptr_t operator""_g(unsigned long long preferred)
{
    static const std::uintptr_t base =
        reinterpret_cast<std::uintptr_t>(GetModuleHandleA(nullptr));
    return base + (static_cast<std::uintptr_t>(preferred) - 0x140000000ull);
}

namespace iw8
{
    // --- dvar (1.42 layout, NOT the one in iw8-mod) ------------------------
    // 1.42 has no name pointer and keeps every value twice: plain, plus an
    // encrypted copy the game actually reads. Never write a value directly, always
    // go through game::Dvar_SetBool. The plain copy is fine for reading.
    struct dvar_t
    {
        std::uint32_t checksum;    // 0x00 name hash
        std::uint32_t flags;       // 0x04
        std::uint8_t  level;       // 0x08
        std::uint8_t  type;        // 0x09
        std::uint8_t  pad0[0x02];  // 0x0A
        std::uint16_t hashNext;    // 0x0C
        std::uint8_t  pad1[0x02];  // 0x0E
        bool          enabled;     // 0x10 plain copy (read only)
        std::uint8_t  pad2[0x17];  // 0x11
        std::uint64_t encrypted;   // 0x28
        std::uint8_t  rest[0x58];  // 0x30 latched, reset, domain, callback
    };
    static_assert(sizeof(dvar_t) == 0x88, "dvar_t size");
    // With either flag set, the game ignores attempts to change the dvar.
    constexpr std::uint32_t DVAR_NOWRITE = 0x2000 | 0x0800;

    enum StatsSource : int { STATS_ONLINE = 0, STATS_OFFLINE = 1 };

    // --- local user (xenonUserData.m_guardedUserData[n]) -------------------
    struct XenonUserData
    {
        int           signinState;      // 0x000
        char          username[0x24];   // 0x004
        int           battleTagNumber;  // 0x028 the 1234 in Name#1234, else 0
        std::uint32_t usernameHash;     // 0x02C
        char          fullName[0x40];   // 0x030
        char          platformName[0x28]; // 0x070
        std::uint64_t xuid;             // 0x098
        char          xuidString[0x20]; // 0x0A0
        std::uint64_t platformId;       // 0x0C0
        std::uint8_t  rest[0x50];       // 0x0C8
    };
    static_assert(sizeof(XenonUserData) == 0x118, "XenonUserData size");

    // Tail of the per-source stats block (block size 0x1B0D0, tail at 0x1B0C8).
    struct PlayerStatsTail
    {
        int  validatedStatsData; // 0 = no error
        bool statsFetched;
        bool onlineStatWritePending; // set when stats change; triggers the upload
    };
    // Per-controller "refresh daily/periodic challenges" requests.
    struct ChallengeRefreshFlags { bool daily; bool periodic; };
    struct CmdText { char* data; int maxsize; int cursize; };
    struct CmdFunction { CmdFunction* next; const char* name; void* function; };

    // --- battle.net auth object --------------------------------------------
    // Layout exactly as supplied; field names kept as in the pasted struct.
    class BNetClass
    {
    public:
        int           m_State;        // 0x0000
    private:
        char          pad_0004[0x02CC];
    public:
        bool          m_FinishedAuth; // 0x02D0
    private:
        char          pad_02D1[0x0023];
    public:
        int           m_Var3;         // 0x02F4
        char          m_Var4;         // 0x02F8
    private:
        char          pad_02F9[0x0003];
    public:
        int           m_Var5;         // 0x02FC
    };
    static_assert(sizeof(BNetClass) == 0x0300, "BNetClass size");

    // --- presence (layouts from iw8-mod engine/iw8) ------------------------
    struct CrossTitlePresenceData
    {
        std::uint64_t m_PlatformID;   // 0x0000
        std::uint32_t m_Version;      // 0x0008
        std::uint32_t m_TitleID;      // 0x000C
        std::uint8_t  m_Platform;     // 0x0010 (bdPlatformType)
        bool          m_Online;       // 0x0011
        char          pad_0012[0x0006];
    };
    static_assert(sizeof(CrossTitlePresenceData) == 0x0018, "CrossTitlePresenceData size");

    struct SocialPresence
    {
        CrossTitlePresenceData m_CrossTitlePresenceData; // 0x0000
        std::uint32_t m_SessionFlags; // 0x0018
        char          m_ClanTag[12];  // 0x001C
        char          m_Version;      // 0x0028
        char          m_Context;      // 0x0029
        char          m_GameType;     // 0x002A
        char          m_MapIndex;     // 0x002B
        char          m_Flags;        // 0x002C
        char          m_InputType;    // 0x002D
        char          pad_002E[0x0002];
    };
    static_assert(sizeof(SocialPresence) == 0x0030, "SocialPresence size");

    struct LocalUserPresenceData
    {
        SocialPresence m_Current;     // 0x0000
        int m_LastUpdateTimestamp;    // 0x0030
        int m_NextUpdateTimestamp;    // 0x0034
    };
    static_assert(sizeof(LocalUserPresenceData) == 0x0038, "LocalUserPresenceData size");


    struct lua_State; // opaque

    enum DWOnlineStatus : int
    {
        DW_LIVE_DISCONNECTED = 0,
        DW_LIVE_CONNECTING   = 1,
        DW_LIVE_CONNECTED    = 2,
    };

    enum LocalClientNum : int { LOCAL_CLIENT_0 = 0 };

    struct luaL_Reg
    {
        const char* name;                           // 0x00
        int(__fastcall* func)(lua_State*);          // 0x08
    };

    // --- GSC scriptfile asset (0x28 bytes) ---------------------------------
    struct ScriptFile
    {
        const char*  name;          // 0x00
        int          compressedLen; // 0x08  (size of `buffer`)
        int          len;           // 0x0C  (uncompressed length)
        int          bytecodeLen;   // 0x10  (size of `bytecode`)
        std::uint8_t pad[0x04];     // 0x14
        char*        buffer;        // 0x18  (compressed blob)
        char*        bytecode;      // 0x20
    };
    static_assert(sizeof(ScriptFile) == 0x28, "ScriptFile size");
}

namespace game
{
    // Function typedefs -----------------------------------------------------
    using Dvar_RegisterBool_t      = iw8::dvar_t*(__fastcall*)(const char* name, bool value,
                                                               std::uint32_t flags, const char* desc);
    using Dvar_FindVarByName_t     = iw8::dvar_t*(__fastcall*)(const char* name);
    using dwGetLogOnStatus_t       = iw8::DWOnlineStatus(__fastcall*)(int controllerIndex);
    using Live_IsSignedInDW_t      = bool(__fastcall*)(int controllerIndex);
    using Unk_IsSignedInBnet_t     = bool(__fastcall*)();
    using CL_GetSignInState_t      = int(__fastcall*)(int controllerIndex);
    using luaL_openlib_t           = void(__fastcall*)(iw8::lua_State* L, const char* libname,
                                                       const iw8::luaL_Reg* l, std::uint32_t nup);
    using lua_pushboolean_t        = void(__fastcall*)(iw8::lua_State* L, int b);
    using R_EndFrame_t             = void(__fastcall*)();
    using LUI_OpenMenu_t           = void(__fastcall*)(iw8::LocalClientNum, const char* menu,
                                                       int popup, int modal, int exclusive);
    // --- GSC / fastfile loader -------------------------------------------
    using Load_ScriptFile_t        = void(__fastcall*)(int atStreamStart);
    using ProcessScriptFile_t      = void(__fastcall*)(void* a, iw8::ScriptFile* script);
    using Load_Stream_t            = void(__fastcall*)(int atStreamStart, void* ptr, std::size_t size);
    using Load_XString_t           = void(__fastcall*)(int atStreamStart);
    using DB_ReadXFile_t           = void(__fastcall*)(void* ptr, std::size_t size);
    using DB_PushStreamPos_t       = void(__fastcall*)(int block);
    using DB_PopStreamPos_t        = void(__fastcall*)();
    using DB_PatchMem_PushAsset_t  = void(__fastcall*)(int assetType, iw8::ScriptFile* script);
    using DB_PatchMem_PopAsset_t   = void(__fastcall*)();

    // --- auth ------------------------------------------------------------
    using BattleNet_BeginAuth_t       = void(__fastcall*)(iw8::BNetClass* bnet);
    using Bnet_OnDisconnect_t         = void(__fastcall*)(int reason);
    using Live_SetUserName_t          = void(__fastcall*)(int controller, const char* name);
    using Live_SetUserXUID_t          = void(__fastcall*)(int controller, std::uint64_t xuid);
    using GamerProfile_LogInProfile_t = void(__fastcall*)(int controller);
    using LoadSavedAchievements_t     = void(__fastcall*)();
    using LiveStorage_StatsInit_t     = void(__fastcall*)(int controller, bool, bool, iw8::StatsSource);
    using LiveStorage_WriteOnlineStats_t = void(__fastcall*)(int controller);
    using DDL_LoadAsset_t             = void*(__fastcall*)(const char* name);
    using Dvar_SetBool_t              = void(__fastcall*)(iw8::dvar_t* dvar, bool value);
    using Dvar_SetFromString_t        = void(__fastcall*)(iw8::dvar_t* dvar, const char* text, int source); // any type
    using Sys_CriticalSection_t       = void(__fastcall*)(int id);

    // Resolved pointers (filled by resolve()). nullptr => sig failed.
    inline BattleNet_BeginAuth_t       BattleNet_BeginAuth       = nullptr;
    inline Bnet_OnDisconnect_t         Bnet_OnDisconnect         = nullptr;
    inline Live_SetUserName_t          Live_SetUserName          = nullptr;
    inline Live_SetUserXUID_t          Live_SetUserXUID          = nullptr;
    inline GamerProfile_LogInProfile_t GamerProfile_LogInProfile = nullptr;
    inline LoadSavedAchievements_t     LoadSavedAchievements     = nullptr;
    inline LiveStorage_StatsInit_t     LiveStorage_StatsInit     = nullptr;
    inline LiveStorage_WriteOnlineStats_t LiveStorage_WriteOnlineStats = nullptr;
    inline DDL_LoadAsset_t             DDL_LoadAsset             = nullptr;
    inline Dvar_SetBool_t              Dvar_SetBool              = nullptr;
    inline Dvar_SetFromString_t        Dvar_SetFromString        = nullptr;
    inline Sys_CriticalSection_t       Sys_EnterCriticalSection  = nullptr;
    inline Sys_CriticalSection_t       Sys_LeaveCriticalSection  = nullptr;
    inline iw8::PlayerStatsTail*       playerStats               = nullptr; // controller 0, online
    inline iw8::ChallengeRefreshFlags* challengeRefresh          = nullptr; // controller 0
    inline iw8::dvar_t**               xblive_loggedin           = nullptr;
    inline iw8::CmdText*               cmd_text                  = nullptr; // client 0
    inline void**                      LUI_luaVM                 = nullptr;
    inline int*                        g_keyCatchers             = nullptr; // client 0
    inline int& keyCatchers() { return *g_keyCatchers; }

    using Com_ErrorInternal_t = void(__fastcall*)(int code, const char* fmt, char* args);
    inline Com_ErrorInternal_t Com_ErrorInternal = nullptr;

    // Dvar storage: a pool of dvar_t chained by index through hash buckets.
    struct DvarRegistry
    {
        static constexpr int BUCKETS = 0x1D5D;
        iw8::dvar_t*   pool    = nullptr;
        std::uint16_t* buckets = nullptr; // 0xFFFF = empty
        volatile LONG* readers = nullptr;
        volatile LONG* writer  = nullptr;
    };
    inline DvarRegistry dvarRegistry;
    inline DWORD* mainThreadId = nullptr; // the game ignores dvar writes from other threads
    inline bool on_main_thread() { return !mainThreadId || *mainThreadId == GetCurrentThreadId(); }
    inline iw8::CmdFunction** cmd_functions = nullptr; // head of the command list

    // Script bytecode must sit inside one fixed memory region (function handles are
    // offsets into it). These hand out 64 KB pages from that region.
    using ScriptMemory_Take_t = void*(__fastcall*)(void* arena, std::size_t size);
    inline ScriptMemory_Take_t ScriptMemory_Take = nullptr;
    inline std::uint8_t*       scriptMemory      = nullptr; // { u32 pages; u8* base; ... SRWLOCK @0x78B8 }

    // Script VM. Functions are looked up by the number 1.42 gives their name.
    using ProcessScript_t = void(__fastcall*)(void* scrContext, const char* name);
    inline ProcessScript_t ProcessScript = nullptr;
    using Scr_BeginLoadScripts_t = void(__fastcall*)(void* scrContext, unsigned char mode);
    inline Scr_BeginLoadScripts_t Scr_BeginLoadScripts = nullptr;
    using Scr_EndLoadScripts_t = void(__fastcall*)(void* scrContext);
    inline Scr_EndLoadScripts_t Scr_EndLoadScripts = nullptr;
    using Scr_LoadScript_t = unsigned(__fastcall*)(void* scrContext, const char* name);
    inline Scr_LoadScript_t Scr_LoadScript = nullptr;
    using Scr_GetFunctionHandle_t = unsigned(__fastcall*)(void* scrContext, const char* script, unsigned function);
    inline Scr_GetFunctionHandle_t Scr_GetFunctionHandle = nullptr;
    using Scr_ExecThread_t = unsigned(__fastcall*)(void* scrContext, unsigned handle, unsigned params);
    inline Scr_ExecThread_t Scr_ExecThread = nullptr;
    using Scr_FreeThread_t = void(__fastcall*)(void* scrContext, unsigned thread);
    inline Scr_FreeThread_t Scr_FreeThread = nullptr;
    using G_Spawn_LoadStructs_t = void(__fastcall*)();
    inline G_Spawn_LoadStructs_t G_Spawn_LoadStructs = nullptr;
    using MP_LoadScripts_t = void(__fastcall*)(const char* params);
    inline MP_LoadScripts_t MP_LoadScripts = nullptr;
    using ScriptContext_Server_t = void*(__fastcall*)();
    inline ScriptContext_Server_t ScriptContext_Server = nullptr;

    // The game inlines Cbuf_AddText everywhere on 1.42; this is the same code.
    void Cbuf_AddText(const char* text);

    inline Dvar_RegisterBool_t  Dvar_RegisterBool  = nullptr;
    inline Dvar_FindVarByName_t Dvar_FindVarByName = nullptr;
    inline dwGetLogOnStatus_t   dwGetLogOnStatus   = nullptr;
    inline Live_IsSignedInDW_t  Live_IsSignedInDW  = nullptr;
    inline Unk_IsSignedInBnet_t Unk_IsSignedInBnet = nullptr;
    inline CL_GetSignInState_t  CL_GetSignInState  = nullptr;
    inline luaL_openlib_t       luaL_openlib       = nullptr;
    inline lua_pushboolean_t    lua_pushboolean    = nullptr;
    inline R_EndFrame_t         R_EndFrame         = nullptr;
    inline LUI_OpenMenu_t       LUI_OpenMenu       = nullptr;

    // GSC loader functions
    inline Load_ScriptFile_t       Load_ScriptFile       = nullptr;
    inline ProcessScriptFile_t     ProcessScriptFile     = nullptr;
    inline Load_Stream_t           Load_Stream           = nullptr;
    inline Load_XString_t          Load_XString          = nullptr;
    inline DB_ReadXFile_t          DB_ReadXFile          = nullptr;
    inline DB_PushStreamPos_t      DB_PushStreamPos      = nullptr;
    inline DB_PopStreamPos_t       DB_PopStreamPos       = nullptr;
    inline DB_PatchMem_PushAsset_t DB_PatchMem_PushAsset = nullptr;
    inline DB_PatchMem_PopAsset_t  DB_PatchMem_PopAsset  = nullptr;

    // Address of Live_IsInSystemlinkLobby, as raw bytes (patch target for patches()).
    inline std::uint8_t*        Live_IsInSystemlinkLobby = nullptr;

    // Data pointers
    // On 1.42 the "Unk_BNetClass" sig resolves straight to the instance base
    // (state int lives at +0x00), so this is a direct pointer, not a pointer-to-pointer.
    inline iw8::BNetClass*      g_bnet             = nullptr;
    inline bool*                g_contentEnumDone  = nullptr;

    // Sign-in state array base + per-controller element stride (0x46 for 1.42).
    inline int*                 g_signInState      = nullptr;
    constexpr int               SIGNIN_STRIDE      = 0x46;

    // XUID spoof globals. Check1 is resolved in game.cpp. Check2 only exists on the
    // 1.20 replay build, so it stays null on 1.42 and its write is skipped.
    inline std::uint64_t*       unk_XUIDCheck1     = nullptr;
    inline std::uint64_t*       unk_XUIDCheck2     = nullptr;
    // Only entry [0] is used. 1.42 walks this data with a 0x118 stride, so don't
    // assume [1] is the next user.
    inline iw8::LocalUserPresenceData (*s_presenceData)[8] = nullptr;

    // GSC loader "current pointer" globals (set by the Load_*Ptr helpers).
    inline iw8::ScriptFile**    varScriptFile      = nullptr;
    inline char**               varXString         = nullptr;
    inline char**               varConstChar       = nullptr;
    inline char**               varbyte            = nullptr;
    inline char**               g_streamPosGlob_pos= nullptr;

    // Resolve everything for 1.42.1.10125479. Returns count of failures.
    int resolve();
}
