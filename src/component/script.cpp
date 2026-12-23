// script.cpp - compiles and runs the scripts in Promethium-Client/CustomScripts.
//
// Same idea as the S4 client's GSC loader, plus a built-in compiler:
//   1. the game starts loading a match's scripts  -> compile every .gsc in the folder
//   2. it's about to finish                       -> load them next to the game's own
//   3. the map's entities are ready               -> call main(), then init(), in each
//
// Any file name works, and ready-made .gscbin files still load. Nothing of the game's is
// replaced, unless a file is named after one of its scripts (scripts/mp/playercards.gsc,
// or by number, 1892.gscbin): then it's used instead, and the game calls it itself.
//
// Bytecode goes into pages from the game's own script memory, because function handles
// are offsets into that region.
#include "script.h"
#include "dvars.hpp"
#include "gsc_compiler.hpp"
#include "log.hpp"
#include "overlay/common.hpp"
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <vector>

namespace fs = std::filesystem;

namespace
{
    const char* const SCRIPT_DIR = "Promethium-Client/CustomScripts";
    constexpr unsigned TOKEN_MAIN = 0x254, TOKEN_INIT = 0x204; // 1.42's ids for these names

    struct Entry
    {
        std::string name;        // as the game asks for it
        std::string label;       // as the user knows it
        bool        run = false; // call main/init ourselves
        gsc_compiler::Script bin;
        ScriptFile  asset{};
        unsigned    main = 0, init = 0;
    };
    // Script memory is never given back, so each name keeps its pages between matches.
    struct Pages { char* code = nullptr; std::size_t capacity = 0; };

    std::map<std::string, std::unique_ptr<Entry>> g_scripts; // by game name, without .gsc
    std::map<std::string, Pages> g_pages;
    void*       g_context = nullptr; // set while a match with custom scripts is loaded
    std::string g_map, g_gametype;

    utils::hook::detour begin_hook, end_hook, process_hook, spawn_hook, mp_load_hook;

    std::string lower(std::string s) { for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 32; return s; }
    bool is_number(const std::string& s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }); }

    // How the game's name for a script maps to a key in g_scripts.
    std::string key(const std::string& name)
    {
        auto k = lower(name);
        if (k.size() > 4 && k.compare(k.size() - 4, 4, ".gsc") == 0) k.resize(k.size() - 4);
        return k;
    }

    // name\0, int compressedLen, int len, int bytecodeLen, buffer, bytecode
    gsc_compiler::Script read_gscbin(const fs::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        const std::string d((std::istreambuf_iterator<char>(in)), {});
        const auto z = d.find('\0');
        int vars[3]{};
        if (z != std::string::npos && d.size() >= z + 1 + sizeof(vars)) std::memcpy(vars, d.data() + z + 1, sizeof(vars));
        const std::size_t body = z + 1 + sizeof(vars), room = d.size() > body ? d.size() - body : 0;
        if (vars[0] <= 0 || vars[1] <= 0 || vars[2] <= 0 ||
            static_cast<std::size_t>(vars[0]) > room || static_cast<std::size_t>(vars[2]) > room - vars[0])
            throw std::runtime_error("not a valid .gscbin file");
        gsc_compiler::Script s;
        s.sourceLen = vars[1];
        s.buffer.assign(d.begin() + body, d.begin() + body + vars[0]);
        s.bytecode.assign(d.begin() + body + vars[0], d.begin() + body + vars[0] + vars[2]);
        return s;
    }

    // Compiles or reads everything in the folder. A file with a mistake is reported and
    // skipped; the others still load.
    std::map<std::string, std::unique_ptr<Entry>> build_all()
    {
        std::map<std::string, std::unique_ptr<Entry>> out;
        std::error_code ec;
        const fs::path root = SCRIPT_DIR;
        std::vector<fs::path> files;
        for (const auto& e : fs::recursive_directory_iterator(root, ec))
        {
            const auto ext = lower(e.path().extension().string());
            if (e.is_regular_file(ec) && (ext == ".gsc" || ext == ".gscbin")) files.push_back(e.path());
        }
        // Source first, so foo.gsc wins over an old foo.gscbin.
        std::sort(files.begin(), files.end(), [](const fs::path& a, const fs::path& b) {
            const bool sa = lower(a.extension().string()) == ".gsc", sb = lower(b.extension().string()) == ".gsc";
            return sa != sb ? sa : a < b; });

        std::vector<std::string> seen;
        gsc_compiler::Compiler compiler(root);
        for (const auto& path : files)
        {
            const bool source = lower(path.extension().string()) == ".gsc";
            const auto shown  = path.lexically_relative(root).generic_string();
            auto name = lower(fs::path(shown).replace_extension().generic_string());
            if (std::find(seen.begin(), seen.end(), name) != seen.end())
            {
                con_log("script: skipped %s, there's a .gsc with the same name", shown.c_str());
                continue;
            }
            seen.push_back(name);
            try
            {
                auto e = std::make_unique<Entry>();
                e->bin   = source ? compiler.compile(path) : read_gscbin(path);
                e->label = shown;
                e->run   = !is_number(name) && name.rfind("scripts/", 0) != 0; // scripts/... is the game's own tree
                // Names the game has a number for are asked for by number, others as "name.gsc".
                if (const auto id = compiler.script_id(name)) name = std::to_string(id);
                e->name = is_number(name) ? name : name + ".gsc";
                con_log("script: %s %s", source ? "compiled" : "read", shown.c_str());
                out[name] = std::move(e);
            }
            catch (const std::exception& ex) { con_log("script: %s has an error:\n%s", shown.c_str(), ex.what()); }
        }
        return out;
    }

    // The compiler is recursive, so give it a roomy stack instead of the game thread's.
    std::map<std::string, std::unique_ptr<Entry>> build_all_on_worker()
    {
        std::map<std::string, std::unique_ptr<Entry>> out;
        const auto work = [](void* p) -> DWORD {
            try { *static_cast<decltype(out)*>(p) = build_all(); }
            catch (const std::exception& e) { con_log("script: %s", e.what()); }
            return 0;
        };
        HANDLE t = CreateThread(nullptr, 16 << 20, static_cast<LPTHREAD_START_ROUTINE>(work), &out, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (!t) { con_log("script: couldn't start the compiler"); return out; }
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
        return out;
    }

    // Script-region pages for `size` bytes, or nullptr.
    char* alloc_script_memory(std::size_t size)
    {
        if (!game::ScriptMemory_Take || !game::scriptMemory) return nullptr;
        auto* arena = game::scriptMemory;
        if (!*reinterpret_cast<void**>(arena + 8)) return nullptr; // not set up yet
        size = (size + 0xFFFF) & ~std::size_t(0xFFFF);
        auto* lock = reinterpret_cast<PSRWLOCK>(arena + 0x78B8);
        AcquireSRWLockExclusive(lock);
        auto* p = static_cast<char*>(game::ScriptMemory_Take(arena, size));
        ReleaseSRWLockExclusive(lock);
        if (!p) return nullptr;
        for (auto* at = p; at < p + size;)
        {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(at, &mbi, sizeof(mbi))) return nullptr;
            const auto n = std::min<std::size_t>(static_cast<char*>(mbi.BaseAddress) + mbi.RegionSize - at, p + size - at);
            if (mbi.State == MEM_RESERVE && !VirtualAlloc(at, n, MEM_COMMIT, PAGE_READWRITE)) return nullptr;
            if (mbi.State == MEM_FREE) return nullptr;
            at += n;
        }
        return p;
    }

    // Puts a script into script memory. Always a fresh copy: the game rewrites bytecode in
    // place when it links a script.
    bool prepare(Entry& e)
    {
        auto& pages = g_pages[e.name];
        const std::size_t need = e.bin.bytecode.size() + 1;
        if (need > pages.capacity)
        {
            char* code = alloc_script_memory(need);
            if (!code) { con_log("script: no script memory left for %s", e.label.c_str()); return false; }
            pages = { code, (need + 0xFFFF) & ~std::size_t(0xFFFF) };
        }
        std::memcpy(pages.code, e.bin.bytecode.data(), e.bin.bytecode.size());
        pages.code[e.bin.bytecode.size()] = 0;
        e.asset = {};
        e.asset.name          = e.name.c_str();
        e.asset.compressedLen = static_cast<int>(e.bin.buffer.size());
        e.asset.len           = e.bin.sourceLen;
        e.asset.bytecodeLen   = static_cast<int>(e.bin.bytecode.size());
        e.asset.buffer        = e.bin.buffer.data();
        e.asset.bytecode      = pages.code;
        return true;
    }

    bool in_menus()
    {
        auto gametype = g_gametype;
        if (gametype.empty())
            if (const auto* d = dvars::find("g_gametype")) gametype = dvars::current(d);
        return gametype == "frontend" || g_map.find("frontend") != std::string::npos;
    }

    // ---- the game's script loading, in the order it happens ----------------------

    // Multiplayer only: tells us which map and mode is loading. The menus are a map too.
    void mp_load(const char* params)
    {
        g_map = lower(std::string(params, strnlen(params, 0x40)));
        g_gametype = lower(std::string(params + 0x40, strnlen(params + 0x40, 0x40)));
        mp_load_hook.invoke<void>(params);
        g_map.clear(); g_gametype.clear();
    }

    void begin_load_scripts(void* context, unsigned char mode)
    {
        begin_hook.invoke<void>(context, mode);
        if (context != game::ScriptContext_Server()) return;
        g_context = nullptr;
        g_scripts.clear();
        if (in_menus()) return;
        LOG("script: match loading (map %s, mode %s)", g_map.c_str(), g_gametype.c_str());
        g_scripts = build_all_on_worker();
        for (auto it = g_scripts.begin(); it != g_scripts.end();) it = prepare(*it->second) ? std::next(it) : g_scripts.erase(it);
        if (!g_scripts.empty()) g_context = context;
    }

    void end_load_scripts(void* context)
    {
        if (g_context && context == g_context)
            for (auto& [name, e] : g_scripts)
            {
                if (!e->run) continue;
                if (!game::Scr_LoadScript(context, e->name.c_str())) { con_log("script: the game couldn't load %s", e->label.c_str()); continue; }
                e->main = game::Scr_GetFunctionHandle(context, e->name.c_str(), TOKEN_MAIN);
                e->init = game::Scr_GetFunctionHandle(context, e->name.c_str(), TOKEN_INIT);
                LOG("script: loaded %s (main %X, init %X)", e->label.c_str(), e->main, e->init);
                if (!e->main && !e->init) con_log("script: %s has no main() or init(), so nothing in it starts by itself", e->label.c_str());
            }
        end_hook.invoke<void>(context);
    }

    // The game asks for a script by name; hand over ours if there is one.
    void process_script(void* context, const char* name)
    {
        if (g_context && context == g_context && name)
            if (const auto it = g_scripts.find(key(name)); it != g_scripts.end())
            {
                LOG("script: linking %s", it->second->label.c_str());
                ProcessScriptFile(context, &it->second->asset);
                return;
            }
        process_hook.invoke<void>(context, name);
    }

    void spawn_load_structs()
    {
        spawn_hook.invoke<void>();
        if (!g_context || g_context != game::ScriptContext_Server()) return;
        const auto run = [](const Entry& e, unsigned handle, const char* function) {
            if (!handle) return;
            con_log("script: running %s %s()", e.label.c_str(), function);
            if (const auto thread = game::Scr_ExecThread(g_context, handle, 0)) game::Scr_FreeThread(g_context, thread);
        };
        for (const auto& [name, e] : g_scripts) run(*e, e->main, "main");
        for (const auto& [name, e] : g_scripts) run(*e, e->init, "init");
    }

    void dump_gsc_script(std::ofstream& stream, ScriptFile* scriptfile)
    {
        stream.write(scriptfile->name, std::strlen(scriptfile->name) + 1);
        stream.write(reinterpret_cast<char*>(&scriptfile->compressedLen), 4);
        stream.write(reinterpret_cast<char*>(&scriptfile->len), 4);
        stream.write(reinterpret_cast<char*>(&scriptfile->bytecodeLen), 4);
        stream.write(scriptfile->buffer, scriptfile->compressedLen);
        stream.write(scriptfile->bytecode, scriptfile->bytecodeLen);
    }
}

void ProcessScriptFile(void* scrContext, ScriptFile* scriptfile)
{
    if (script::g_dumpScripts && scriptfile && scriptfile->name && scriptfile->buffer && scriptfile->bytecode)
    {
        try
        {
            const std::string name = scriptfile->name;
            const fs::path path = fs::path("gsc_dump") / (name.find(".gsc") != std::string::npos ? name + "bin" : name + ".gscbin");
            if (name.find("..") == std::string::npos)
            {
                fs::create_directories(path.parent_path());
                std::ofstream gscbin_file(path, std::ios::out | std::ios::binary);
                if (gscbin_file.is_open()) dump_gsc_script(gscbin_file, scriptfile);
            }
        }
        catch (const std::exception& e) { LOG("script dump: %s", e.what()); }
    }

    process_script_file.invoke<void>(scrContext, scriptfile);
}

namespace script
{
    void install()
    {
        std::error_code ec;
        fs::create_directories(SCRIPT_DIR, ec); // so there's a folder to drop files into

        const auto hook = [](utils::hook::detour& d, void* target, void* stub, const char* name) {
            d.create(target, stub);
            LOG("hooked %s @ %p", name, target);
        };
        if (game::ProcessScriptFile) hook(process_script_file, (void*)game::ProcessScriptFile, (void*)::ProcessScriptFile, "ProcessScriptFile");
        // All or nothing: half of these would leave the game with scripts it can't finish loading.
        if (!game::ProcessScriptFile || !game::Scr_BeginLoadScripts || !game::Scr_EndLoadScripts || !game::ProcessScript ||
            !game::G_Spawn_LoadStructs || !game::Scr_LoadScript || !game::Scr_GetFunctionHandle || !game::Scr_ExecThread ||
            !game::Scr_FreeThread || !game::ScriptContext_Server || !game::ScriptMemory_Take)
        {
            LOG("custom scripts are off: some script functions weren't found");
            return;
        }
        if (game::MP_LoadScripts) hook(mp_load_hook, (void*)game::MP_LoadScripts, (void*)mp_load, "MP_LoadScripts");
        hook(begin_hook, (void*)game::Scr_BeginLoadScripts, (void*)begin_load_scripts, "Scr_BeginLoadScripts");
        hook(end_hook, (void*)game::Scr_EndLoadScripts, (void*)end_load_scripts, "Scr_EndLoadScripts");
        hook(process_hook, (void*)game::ProcessScript, (void*)process_script, "ProcessScript");
        hook(spawn_hook, (void*)game::G_Spawn_LoadStructs, (void*)spawn_load_structs, "G_Spawn_LoadStructs");
    }

    // Compile without starting a match, to check for mistakes.
    void command(const std::string&)
    {
        const auto scripts = build_all_on_worker();
        if (scripts.empty()) { con_log("No working scripts in %s", SCRIPT_DIR); return; }
        for (const auto& [name, e] : scripts)
            con_log("%s: %s", e->label.c_str(), e->run ? "ready, runs when a match loads" : "ready, replaces the game's own script");
    }
}
