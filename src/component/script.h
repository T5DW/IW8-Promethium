#pragma once // this code is the .h file
#include "game.hpp"
#include "utils/hook.hpp"
#include <atomic>
#include <string>

using iw8::ScriptFile;

inline utils::hook::detour process_script_file;
void ProcessScriptFile(void* scrContext, ScriptFile* scriptfile);

namespace script
{
    inline std::atomic<bool> g_dumpScripts{ false }; // console: g_dumpScripts 1
    void install();
    void command(const std::string& arg);            // console: script
}
