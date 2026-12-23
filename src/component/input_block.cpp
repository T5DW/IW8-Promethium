// The game reads the keyboard through a low-level hook on its own input thread, which runs
// before any window message or raw-input call the overlay can filter. Everything it reads
// ends up in Sys_QueEvent though, so that is where typing gets stopped.
#include "input_block.hpp"
#include "game.hpp"
#include "log.hpp"
#include "overlay/overlay.hpp"
#include "utils/hook.hpp"
#include <atomic>

namespace input_block
{
    namespace
    {
        enum EventType { EV_KEY = 1, EV_CHAR = 2 };
        utils::hook::detour que_event_hook, gamepad_button_hook, gamepad_axis_hook, mouse_move_hook;

        // Keys and gamepad buttons whose press was swallowed. They stay swallowed until
        // released, so holding Esc to close the console can't also back out of the lobby.
        std::atomic<bool> g_keys[0x200], g_buttons[0x200];

        bool swallow(std::atomic<bool> (&held)[0x200], int key, bool down)
        {
            if (key < 0 || key >= 0x200) return overlay::opened() && down;
            if (!down) return held[key].exchange(false); // a release we never blocked goes through
            if (overlay::opened()) held[key] = true;
            return held[key];
        }

        void que_event(int time, int type, int value, int value2, int ptrLength, void* ptr)
        {
            if (type == EV_KEY && swallow(g_keys, value, value2 & 1)) return;
            if (type == EV_CHAR && overlay::opened()) return;
            que_event_hook.invoke<void>(time, type, value, value2, ptrLength, ptr);
        }

        void gamepad_button(int port, int button, int event, unsigned time)
        {
            if (swallow(g_buttons, button, event != 0)) return;
            gamepad_button_hook.invoke<void>(port, button, event, time);
        }

        void gamepad_axis(int port, int axis, int value, unsigned time)
        {
            gamepad_axis_hook.invoke<void>(port, axis, overlay::opened() ? 0 : value, time);
        }

        int mouse_move(int client, int x, int y, int dx, int dy)
        {
            return overlay::opened() ? 0 : mouse_move_hook.invoke<int>(client, x, y, dx, dy);
        }
    }

    void install()
    {
        const auto hook = [](utils::hook::detour& d, const char* sig, void* stub, const char* name) {
            void* target = mem::scan(sig);
            if (!target) { LOG("sig FAIL: %s (input can reach the game while the console is open)", name); return; }
            d.create(target, stub);
            LOG("hooked %s @ %p", name, target);
        };
        hook(que_event_hook,                                                    // 0x3225150
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 8B F9 41 8B F1 B9 12 00 00 00",
            (void*)que_event, "Sys_QueEvent");
        hook(gamepad_button_hook,                                               // 0x37C9410
            "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 41 56 48 83 EC 30 45 8B F1 41 8B E8 8B DA 8B F1 E8",
            (void*)gamepad_button, "CL_GamepadButtonEvent");
        hook(gamepad_axis_hook,                                                 // 0x37C9520
            "48 89 5C 24 20 41 54 41 56 41 57 48 83 EC 20 45 8B E1 48 63 DA 45 8B F8 44 8B F1 E8",
            (void*)gamepad_axis, "CL_GamepadEvent");
        hook(mouse_move_hook,                                                   // 0x384C980
            "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 54 41 56 41 57 48 83 EC 30 45 8B F9 41 8B E8 44 8B F2 8B F1 E8",
            (void*)mouse_move, "CL_MouseEvent");
    }
}
