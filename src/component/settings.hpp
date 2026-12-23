#pragma once
#include <cstdint>
#include <string>

// dgs.ini next to the DLL:
//   [player]
//   name=Unknown Soldier
//   xuid=<hex, generated on first run>
namespace settings
{
    struct Settings { std::string username; std::uint64_t xuid = 0; };
    inline Settings my_settings;

    void load(); // creates the file with defaults if it is missing
    void save_name(const std::string& name);
}
