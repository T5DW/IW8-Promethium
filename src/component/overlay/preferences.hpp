#pragma once
#include "model.hpp"
namespace overlay::preferences {
void load();
bool command(std::string_view line); // console_color, console_save, console_reload, con_*Color
void toggle_output();
std::filesystem::path font();        // first .ttf/.otf in IW8-Promethium/fonts, or empty
}
