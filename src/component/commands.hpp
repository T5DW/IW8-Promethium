// commands.hpp - runs console lines: client commands, dvars, then the game's own commands.
#pragma once
#include <string>
#include <string_view>

namespace commands
{
    void execute(const std::string& line); // may hold several commands separated by ;
    void rebuild_entries();                // refresh the console's autocomplete list
}
