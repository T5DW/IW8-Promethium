// dvars.hpp - find, read and set any 1.42 dvar by its real name.
#pragma once
#include "game.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dvars
{
    enum Type : std::uint8_t
    {
        BOOL, FLOAT, VEC2, VEC3, VEC4, INT, INT64, UINT64, ENUM, STRING, COLOR, COLOR_VEC3, TYPE_COUNT
    };

    struct Name { std::string shown, internal; bool named; };

    // 1.42 ships most dvars under a hidden name: "force_offline_menus" -> "LSTQOKLTRN".
    std::string hide(std::string_view real);

    // Real, plain or hidden name -> dvar. nullptr if the game hasn't registered it.
    iw8::dvar_t* find(std::string_view name);
    // The name the game itself uses for `name` (hidden or plain).
    std::string internal_name(std::string_view name);

    std::vector<iw8::dvar_t*> all();        // every registered dvar
    const Name* name_of(const iw8::dvar_t*); // nullptr if unknown
    std::vector<std::string> unregistered(); // known real names the game hasn't registered

    bool is_known(std::string_view name);    // a real name 1.42 has, registered or not

    std::string current(const iw8::dvar_t*);
    std::string reset(const iw8::dvar_t*);
    std::string domain(const iw8::dvar_t*, std::vector<std::string>* values = nullptr);
    const char* type_name(const iw8::dvar_t*);

    // Sets through the game's own parser, so every type works and the encrypted copy
    // stays right. Works on read-only and cheat dvars. Main/render thread only.
    bool set(iw8::dvar_t*, const std::string& text);
}
