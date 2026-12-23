// SV_AddBot joins a bot through the same door as a real player, using the session of whatever
// Live_GetGameParty returns. Offline that is the empty online lobby, so addbot() returned
// undefined. As in S4-1.16, it now returns g_partyData in systemlink. If that session is still
// missing something, it is filled in, and a refused bot says why in the console.
#include "bots.hpp"
#include "log.hpp"
#include "game.hpp"
#include "mem.hpp"
#include "overlay/common.hpp"
#include "utils/hook.hpp"
#include <cstring>
#include <random>
#include <string>

namespace bots
{
    namespace
    {
        utils::hook::detour game_party_hook, add_bot_hook, can_add_hook, reject_hook;

        std::uint8_t** g_svs;          // server state; +0x72 = "local players only"
        std::uint8_t** g_clients;      // client_t*[count], +8 = connection state, 0 = free
        int*           g_client_count;
        std::uint8_t*  g_keys;         // sessions registered for networking
        void**         g_net;          // the network layer; +0x280 is what turns addresses into sockets
        void*          g_party_data;   // the systemlink/local party; its session is the one the match is hosted on
        std::uint8_t** (*g_session)();             // Live_GetGameParty: PartyData, which starts with its session; +4 = XSESSION_INFO: address 0x54, id 8, key 0x10
        bool  (*g_is_registered)(const void* id);
        void* (*g_register)(void* keys, const void* idAndKey);
        bool  (*g_local_address)(void* out);       // fills 0x54 bytes, false if there isn't one
        bool  (*g_net_running)();

        constexpr std::size_t address_size = 0x54, id_size = 8, key_size = 0x10;

        thread_local bool t_adding = false;        // inside SV_AddBot on this thread
        thread_local std::string t_reason;

        std::uint8_t* rel32(std::uint8_t* at) { std::int32_t d; std::memcpy(&d, at, 4); return at + 4 + d; }

        bool zero(const void* p, std::size_t n)
        {
            const auto* b = static_cast<const std::uint8_t*>(p);
            for (std::size_t i = 0; i < n; ++i) if (b[i]) return false;
            return true;
        }

        int free_slots()
        {
            int n = 0;
            for (int i = 0; i < *g_client_count; ++i) if (g_clients[i] && !g_clients[i][8]) ++n;
            return n;
        }

        // Returns true if a bot can be added now. Never overwrites a session that exists.
        bool prepare_session()
        {
            if (!free_slots()) { t_reason = "the match is full (" + std::to_string(*g_client_count) + " slots)"; return false; }
            if (!g_net_running() || !*g_net || !*reinterpret_cast<void**>(static_cast<std::uint8_t*>(*g_net) + 0x280))
            { t_reason = "the game's network layer isn't running"; return false; }

            auto** slot = g_session();
            if (!slot || !*slot) { t_reason = "the server has no session"; return false; }
            auto* info = *slot + 4;            // not aligned, so go through memcpy
            if (zero(info, address_size))
            {
                std::uint8_t address[address_size]{};
                if (!g_local_address(address)) { t_reason = "this PC has no network address yet"; return false; }
                std::memcpy(info, address, address_size);
                LOG("bots: gave the server session this PC's address");
            }
            if (zero(info + address_size, id_size))
            {
                std::random_device rd;
                std::uint8_t made[id_size + key_size];
                for (auto& b : made) b = static_cast<std::uint8_t>(rd() | 1);
                std::memcpy(info + address_size, made, sizeof made);
                LOG("bots: the server had no session id, made one");
            }
            if (!g_is_registered(info + address_size))
            {
                g_register(g_keys, info + address_size);
                LOG("bots: registered the server session");
            }
            if (!g_is_registered(info + address_size)) { t_reason = "the server session could not be registered"; return false; }
            return true;
        }

        bool can_add()
        {
            if (can_add_hook.invoke<bool>()) return true;
            if ((*g_svs)[0x72]) { t_reason = "the server only allows local players"; return false; }
            return prepare_session() && can_add_hook.invoke<bool>();
        }

        // Every refusal in SV_DirectConnect is sent back to the caller as text. For a bot
        // nobody is there to read it.
        void reject(int socket, void* to, const char* text)
        {
            if (t_adding && text) t_reason = text;
            reject_hook.invoke<void>(socket, to, text);
        }

        // Same patch as S4-1.16's Live_GetGameParty hook. The game hands out the online lobby here,
        // which is empty offline; in systemlink the match lives in g_partyData.
        void* game_party()
        {
            if (reinterpret_cast<bool (*)()>(game::Live_IsInSystemlinkLobby)()) return g_party_data;
            return game_party_hook.invoke<void*>();
        }

        void* add_bot(const char* name, int head, int body, int helmet)
        {
            t_reason.clear();
            t_adding = true;
            // A local-only server takes one player and nobody else, bots included.
            auto* svs = *g_svs;
            const auto local_only = svs[0x72];
            if (local_only) { svs[0x72] = 0; LOG("bots: server was local-only, lifted while a bot joins"); }
            // A bot is recognized by coming from this PC's own address. If that has changed since
            // the lobby was made (new IP, late NAT result), use the current one for the bot only.
            std::uint8_t now[address_size]{}, before[address_size];
            auto** slot = g_session();
            auto* session = slot ? *slot : nullptr;
            const bool moved = session && !zero(session + 4, address_size) && g_net_running() && g_local_address(now)
                && std::memcmp(session + 4, now, address_size) != 0;
            if (moved) { std::memcpy(before, session + 4, address_size); std::memcpy(session + 4, now, address_size); }

            void* bot = add_bot_hook.invoke<void*>(name, head, body, helmet);

            if (moved) { std::memcpy(session + 4, before, address_size); LOG("bots: this PC's address changed since the lobby was made; used the new one"); }
            if (local_only) svs[0x72] = local_only;
            t_adding = false;

            for (auto& c : t_reason) if (c == '\n' || c == '\r') c = ' ';
            if (bot) LOG("bots: added \"%s\", %d slots left", name && *name ? name : "(random name)", free_slots());
            else con_log("addbot failed: %s (%d of %d slots free)", t_reason.empty() ? "the server dropped it without a reason" : t_reason.c_str(),
                         free_slots(), *g_client_count);
            return bot;
        }
    }

    void install()
    {
        auto* add    = mem::scan("40 53 55 56 57 48 81 EC 98 00 00 00 48 8B 05 ? ? ? ? 48 33 C4 48 89 84 24 80 00 00 00 41 8B E9");
        auto* can    = mem::scan("40 53 48 83 EC 20 48 8B 05 ? ? ? ? 80 78 72 00");
        auto* addr   = mem::scan("48 89 5C 24 08 48 89 6C 24 10 56 57 41 56 48 83 EC 20 49 8B E8");
        auto* local  = mem::scan("40 53 48 81 EC 90 00 00 00 48 8B 05 ? ? ? ? 48 33 C4 48 89 84 24 80 00 00 00 48 8B D9 48 8D 0D ? ? ? ?");
        auto* net    = mem::scan("40 53 48 83 EC 20 48 8B 1D ? ? ? ? 48 85 DB 75 7B");
        auto* run    = mem::scan("8B 05 ? ? ? ? 83 C0 FE 83 F8 02 0F 96 C0 C3");
        auto* oob    = mem::scan("48 83 EC 38 48 C7 C0 FF FF FF FF 0F 1F 44 00 00 41 80 7C 00 01 00 48 8D 40 01 75 F4 44 8D 48 01 C7 44 24 20 20 00 00 00");
        // The rest is read out of those functions; make sure the instructions are where 1.42 has them.
        const bool ok = add && can && addr && local && net && run && oob
            && can[0x13] == 0xE8 && can[0x34] == 0xE8 && !std::memcmp(can + 0x3D, "\x44\x8B\x05", 3) && !std::memcmp(can + 0x4E, "\x48\x8D\x15", 3)
            && !std::memcmp(addr + 0xA1, "\x48\x8D\x0D", 3) && addr[0xA8] == 0xE8;
        if (!ok) { LOG("sig FAIL: bots (add=%p can=%p addr=%p local=%p net=%p run=%p oob=%p)", add, can, addr, local, net, run, oob); return; }

        g_svs           = reinterpret_cast<std::uint8_t**>(rel32(can + 0x09));
        g_session       = reinterpret_cast<decltype(g_session)>(rel32(can + 0x14));
        g_is_registered = reinterpret_cast<decltype(g_is_registered)>(rel32(can + 0x35));
        g_client_count  = reinterpret_cast<int*>(rel32(can + 0x40));
        g_clients       = reinterpret_cast<std::uint8_t**>(rel32(can + 0x51));
        g_keys          = rel32(addr + 0xA4);
        g_register      = reinterpret_cast<decltype(g_register)>(rel32(addr + 0xA9));
        g_local_address = reinterpret_cast<decltype(g_local_address)>(local);
        g_net           = reinterpret_cast<void**>(rel32(net + 0x09));
        g_net_running   = reinterpret_cast<decltype(g_net_running)>(run);

        auto* getter = reinterpret_cast<std::uint8_t*>(g_session);
        auto* user = mem::scan("48 89 5C 24 08 57 48 83 EC 20 48 8B DA 48 8B F9 48 85 C9 74 5F 83 3D ? ? ? ? 00 74 2F"); // 0x2CBF490
        if (user && !std::memcmp(user + 0x2A, "\x48\x8D\x0D", 3) && getter[0] == 0xE9 && game::Live_IsInSystemlinkLobby)
        {
            g_party_data = rel32(user + 0x2D);
            game_party_hook.create(getter, (void*)game_party);
            LOG("hooked Live_GetGameParty @ %p, g_partyData = %p", getter, g_party_data);
        }
        else LOG("sig FAIL: Live_GetGameParty/g_partyData (bots may be refused)");

        reject_hook.create(oob, (void*)reject);
        can_add_hook.create(can, (void*)can_add);
        add_bot_hook.create(add, (void*)add_bot);
        LOG("hooked SV_AddBot @ %p, session check @ %p", add, can);
    }
}
