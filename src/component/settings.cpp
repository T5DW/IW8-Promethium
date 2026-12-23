#include "settings.hpp"
#include "log.hpp"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace settings
{
    static bool ini_path(char (&path)[MAX_PATH])
    {
        HMODULE self = nullptr;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCSTR>(&ini_path), &self)) return false;
        GetModuleFileNameA(self, path, MAX_PATH);
        char* slash = std::strrchr(path, '\\');
        if (!slash || (slash - path) + 9 >= MAX_PATH) return false;
        std::strcpy(slash + 1, "dgs.ini");
        return true;
    }

    void load()
    {
        char path[MAX_PATH]{}, buf[64]{};
        const bool have = ini_path(path);

        if (have) GetPrivateProfileStringA("player", "name", "", buf, sizeof(buf), path);
        buf[0x23] = 0; // the game's name buffer is 0x24 bytes
        my_settings.username = buf[0] ? buf : "Unknown Soldier";
        if (have && !buf[0]) WritePrivateProfileStringA("player", "name", my_settings.username.c_str(), path);

        buf[0] = 0;
        if (have) GetPrivateProfileStringA("player", "xuid", "", buf, sizeof(buf), path);
        my_settings.xuid = std::strtoull(buf, nullptr, 16);
        if (!my_settings.xuid)
        {
            LARGE_INTEGER t; QueryPerformanceCounter(&t);
            std::uint64_t r = (static_cast<std::uint64_t>(t.QuadPart) ^ (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32))
                              * 0x9E3779B97F4A7C15ull;
            my_settings.xuid = 0x11CB1243B8D7C31Eull | (r * r); // iw8-mod's XUID scheme
            std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(my_settings.xuid));
            if (have) WritePrivateProfileStringA("player", "xuid", buf, path);
        }
        LOG("player: %s (%016llX)", my_settings.username.c_str(), static_cast<unsigned long long>(my_settings.xuid));
    }

    void save_name(const std::string& name)
    {
        char path[MAX_PATH]{};
        my_settings.username = name;
        // Quoted, or the ini reader drops leading and trailing spaces.
        if (ini_path(path)) WritePrivateProfileStringA("player", "name", ('"' + name + '"').c_str(), path);
    }
}
