#include "commands.hpp"
#include "dvars.hpp"
#include "game.hpp"
#include "script.h"
#include "settings.hpp"
#include "log.hpp"
#include "overlay/model.hpp"
#include "overlay/overlay.hpp"
#include "overlay/preferences.hpp"
#include <algorithm>
#include <fstream>
#include <unordered_set>

namespace commands
{
    using overlay::lower;
    using overlay::model;

    namespace
    {
        struct Local { const char* name; const char* help; };
        const Local k_locals[] = {
            { "player_name",    "player_name <name>: change your name" },
            { "Warzone",        "Set up Warzone (runs br_core.cfg)" },
            { "dvarlist",       "dvarlist [text]: list dvars and their values" },
            { "cmdlist",        "cmdlist [text]: list commands" },
            { "dvarinfo",       "dvarinfo <dvar>: value, default, type and allowed values" },
            { "script",         "script: compile your scripts now and show any mistakes" },
            { "g_dumpScripts",  "g_dumpScripts <0|1>: save every script the game loads to gsc_dump" },
            { "console_color",  "console_color <title|text|input|output> r g b [a]" },
            { "console_save",   "Save console colors" },
            { "console_reload", "Reload console colors" },
            { "clear",          "Clear the console" },
            { "history",        "Show previous commands" },
            { "help",           "Show client commands" },
        };

        struct Word { std::size_t pos, len; };

        // Words of one command. Quotes group words; the quotes stay part of the span.
        std::vector<Word> split(std::string_view s)
        {
            std::vector<Word> w; bool quote = false; std::size_t start = std::string::npos;
            for (std::size_t i = 0; i <= s.size(); ++i)
            {
                const char c = i < s.size() ? s[i] : ' ';
                if (i == s.size() || (!quote && (c == ' ' || c == '\t')))
                {
                    if (start != std::string::npos) { w.push_back({ start, i - start }); start = std::string::npos; }
                    continue;
                }
                if (start == std::string::npos) start = i;
                if (c == '"') quote = !quote;
            }
            return w;
        }

        std::string unquote(std::string_view s)
        {
            if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
            return std::string(s);
        }

        std::string trim(std::string_view s)
        {
            const auto a = s.find_first_not_of(" \t\r\n");
            return a == std::string_view::npos ? "" : std::string(s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1));
        }

        // Everything from word i to the end, as one value.
        std::string rest(const std::string& s, const std::vector<Word>& w, std::size_t i)
        {
            return i < w.size() ? unquote(trim(std::string_view(s).substr(w[i].pos))) : std::string();
        }

        std::vector<std::string> segments(std::string_view s)
        {
            std::vector<std::string> out; bool quote = false; std::size_t begin = 0;
            for (std::size_t i = 0; i <= s.size(); ++i)
            {
                if (i < s.size() && s[i] == '"') quote = !quote;
                if (i == s.size() || (!quote && (s[i] == ';' || s[i] == '\n')))
                {
                    if (auto t = trim(s.substr(begin, i - begin)); !t.empty()) out.push_back(std::move(t));
                    begin = i + 1;
                }
            }
            return out;
        }

        template <class F> void each_native(F&& f)
        {
            if (!game::cmd_functions) return;
            int guard = 0;
            for (auto* c = *game::cmd_functions; c && guard < 8192; c = c->next, ++guard)
                if (c->name && *c->name) f(c->name);
        }

        bool is_native(const std::string& verb)
        {
            bool found = false;
            each_native([&](const char* n) { if (!found && _stricmp(n, verb.c_str()) == 0) found = true; });
            return found;
        }

        bool is_setter(const std::string& v) { return v == "set" || v == "seta" || v == "sets" || v == "setu"; }

        // The game only knows hidden names, so swap them in for text it will run itself
        // later: "bind F1 "toggle cg_fov 65 80"", and "set" on a dvar that doesn't exist yet.
        std::string translate(const std::string& s, int depth = 0)
        {
            const auto w = split(s);
            if (w.empty()) return s;
            const auto verb = lower(unquote(std::string_view(s).substr(w[0].pos, w[0].len)));
            std::string out = s;
            const auto swap = [&](std::size_t i, const std::string& text) { out = out.substr(0, w[i].pos) + text + out.substr(w[i].pos + w[i].len); };
            if (verb == "bind" && w.size() >= 3 && depth < 2)
            {
                std::string body;
                for (const auto& part : segments(rest(s, w, 2))) body += (body.empty() ? "" : ";") + translate(part, depth + 1);
                return s.substr(0, w[2].pos) + '"' + body + '"';
            }
            if ((is_setter(verb) || verb == "reset" || verb == "toggle") && w.size() >= 2)
                swap(1, dvars::internal_name(unquote(std::string_view(s).substr(w[1].pos, w[1].len))));
            else if (depth && !is_native(verb) && dvars::find(verb))
                out = "set " + dvars::internal_name(verb) + s.substr(w[0].pos + w[0].len);
            return out;
        }

        void to_game(const std::string& s) { game::Cbuf_AddText((translate(s) + "\n").c_str()); }

        void show(const std::string& name, const iw8::dvar_t* d)
        {
            con_log("%s = \"%s\"  default \"%s\"", name.c_str(), dvars::current(d).c_str(), dvars::reset(d).c_str());
        }

        void set(const std::string& name, iw8::dvar_t* d, const std::string& value)
        {
            // The game reads "abc" as 0 for number dvars, so catch that here. Everything else
            // is its parser's decision, and what it accepted is read back.
            const bool text = d->type == dvars::STRING || d->type == dvars::ENUM;
            const auto first = value.find_first_not_of(" +-.");
            if (!text && (first == std::string::npos || value[first] < '0' || value[first] > '9'))
            {
                con_log("%s needs a number. %s", name.c_str(), dvars::domain(d).c_str());
                return;
            }
            const auto before = dvars::current(d);
            if (!dvars::set(d, value)) { con_log("Can't set %s: this build's setter wasn't found", name.c_str()); return; }
            const auto after = dvars::current(d);
            con_log("%s = \"%s\"", name.c_str(), after.c_str());
            if (after == before && lower(after) != lower(value) && d->type != dvars::BOOL)
                con_log("  \"%s\" wasn't accepted. %s", value.c_str(), dvars::domain(d).c_str());
        }

        void player_name(const std::string& name)
        {
            const auto current = settings::my_settings.username;
            if (name.empty()) { con_log("player_name = \"%s\"", current.c_str()); return; }
            if (name.size() > 0x23) { con_log("Names can be up to 35 characters"); return; }
            for (const char c : name)
                if (static_cast<unsigned char>(c) < 32) { con_log("That name has characters the game can't show"); return; }
            if (!game::Live_SetUserName) { con_log("Can't change the name: this build's setter wasn't found"); return; }
            settings::save_name(name);
            game::Live_SetUserName(0, name.c_str());
            con_log("Name changed to \"%s\"", name.c_str());
        }

        bool exec_file(const std::string& name)
        {
            if (name.empty()) return false;
            for (const auto& p : { name, name + ".cfg", "players/" + name, "players/" + name + ".cfg" })
            {
                std::ifstream in(p);
                if (!in) continue;
                con_log("exec %s", p.c_str());
                for (std::string l; std::getline(in, l);)
                {
                    if (const auto c = l.find("//"); c != std::string::npos) l.resize(c);
                    static int depth = 0;
                    if (depth < 4) { ++depth; execute(l); --depth; }
                }
                return true;
            }
            return false;
        }

        bool local(const std::string& verb, const std::string& arg)
        {
            auto& m = model();
            if (verb == "player_name") player_name(arg);
            else if (verb == "help") { for (const auto& c : k_locals) if (*c.help) con_log("%s", c.help); }
            else if (verb == "clear") { const std::lock_guard<std::mutex> l(m.mutex); m.output.clear(); }
            else if (verb == "history")
            {
                std::vector<std::string> h; { const std::lock_guard<std::mutex> l(m.mutex); h = m.history; }
                for (const auto& x : h) con_log("%s", x.c_str());
            }
            else if (verb == "dvarlist" || verb == "cmdlist")
            {
                rebuild_entries();
                std::shared_ptr<const overlay::Entries> list; { const std::lock_guard<std::mutex> l(m.mutex); list = m.entries; }
                int n = 0; std::string text;
                for (const auto& e : *list)
                    if (e.command == (verb == "cmdlist") && lower(e.name).find(lower(arg)) != std::string::npos)
                    { ++n; text += e.name + (e.command ? "" : " = " + overlay::current_text(e)) + "\n"; }
                m.log(text); // console only: thousands of lines don't belong in dgs.log
                con_log("%d %s", n, verb == "cmdlist" ? "commands" : "dvars");
            }
            else if (verb == "dvarinfo")
            {
                const auto* d = dvars::find(arg);
                if (!d) con_log("No dvar called \"%s\" is registered", arg.c_str());
                else { show(arg, d); con_log("  type %s, game name %s\n%s", dvars::type_name(d), dvars::internal_name(arg).c_str(), dvars::domain(d).c_str()); }
            }
            else if (verb == "warzone")
                execute("set QTQRQPLNK 1;set MLQNQTRRTK 1;set MKQQKMRORQ 16;exec br_core.cfg");
            else if (verb == "script") script::command(arg);
            else if (verb == "g_dumpscripts")
            {
                if (!arg.empty()) script::g_dumpScripts = arg != "0";
                con_log("g_dumpScripts = \"%d\"", script::g_dumpScripts.load());
            }
            else return false;
            return true;
        }

        void run(const std::string& s)
        {
            const auto w = split(s);
            if (w.empty()) return;
            auto verb = lower(unquote(std::string_view(s).substr(w[0].pos, w[0].len)));
            if (verb[0] == '/' || verb[0] == '\\') { run(s.substr(w[0].pos + 1)); return; }
            const auto word = [&](std::size_t i) { return unquote(std::string_view(s).substr(w[i].pos, w[i].len)); };

            if (overlay::preferences::command(s) || local(verb, rest(s, w, 1))) return;
            if (verb == "exec" && exec_file(rest(s, w, 1))) return;

            if (is_setter(verb) && w.size() >= 3)
            {
                if (auto* d = dvars::find(word(1))) { set(word(1), d, rest(s, w, 2)); return; }
            }
            else if (verb == "reset" && w.size() == 2)
            {
                if (auto* d = dvars::find(word(1))) { set(word(1), d, dvars::reset(d)); return; }
            }
            else if (verb == "toggle" && w.size() >= 2)
            {
                if (auto* d = dvars::find(word(1)))
                {
                    const auto now = dvars::current(d);
                    std::string next = now == "0" ? "1" : "0";
                    if (w.size() > 2)
                    {
                        next = word(2);
                        for (std::size_t i = 2; i < w.size(); ++i)
                            if (lower(word(i)) == lower(now)) { next = word(i + 1 < w.size() ? i + 1 : 2); break; }
                    }
                    set(word(1), d, next);
                    return;
                }
            }

            const bool native = is_native(verb);
            if (!native)
                if (auto* d = dvars::find(word(0)))
                {
                    if (w.size() == 1) { show(word(0), d); const auto i = dvars::domain(d); con_log("%s", i.c_str()); }
                    else set(word(0), d, rest(s, w, 1));
                    return;
                }
            if (!native && dvars::is_known(word(0)))
            {
                const auto hidden = dvars::internal_name(word(0));
                if (w.size() == 1) con_log("%s doesn't exist yet: the game creates it later, often when a map loads", word(0).c_str());
                else { game::Cbuf_AddText(("set " + hidden + " " + s.substr(w[1].pos) + "\n").c_str()); con_log("%s didn't exist yet, so it was created with that value", word(0).c_str()); }
                return;
            }
            if (!native) con_log("\"%s\" isn't a registered command or dvar; passed to the game anyway", word(0).c_str());
            to_game(s);
        }
    }

    void execute(const std::string& line)
    {
        for (const auto& s : segments(line)) run(s);
        model().refresh = true;
    }

    void rebuild_entries()
    {
        auto next = std::make_shared<overlay::Entries>();
        const auto live = dvars::all();
        next->reserve(live.size() + 1024);
        for (const auto* d : live)
        {
            overlay::Entry e;
            const auto* n = dvars::name_of(d);
            char raw[16];
            if (n) e.name = n->shown; else { std::snprintf(raw, sizeof raw, "#%08X", d->checksum); e.name = raw; }
            e.current = dvars::current(d); e.reset = dvars::reset(d); e.available = true;
            e.domain = dvars::domain(d, &e.arguments);
            e.description = std::string(dvars::type_name(d)) + (!n ? ", name unknown" : !n->named ? ", real name unknown" : n->internal != n->shown ? ", game name " + n->internal : "");
            next->push_back(std::move(e));
        }
        for (auto& name : dvars::unregistered()) { overlay::Entry e; e.name = std::move(name); e.domain = "The game hasn't created this dvar yet"; next->push_back(std::move(e)); }
        const auto command = [&](const char* name, const char* help) { overlay::Entry e; e.name = name; e.description = help; e.command = e.available = true; next->push_back(std::move(e)); };
        for (const auto& c : k_locals) if (*c.help) command(c.name, c.help);
        each_native([&](const char* n) { command(n, "game command"); });
        std::stable_sort(next->begin(), next->end(), [](const auto& a, const auto& b) { return _stricmp(a.name.c_str(), b.name.c_str()) < 0; });
        auto& m = model();
        const std::lock_guard<std::mutex> lock(m.mutex);
        m.entries = std::move(next);
    }
}

namespace overlay
{
    void submit(std::string_view text)
    {
        auto& m = model();
        const std::lock_guard<std::mutex> lock(m.mutex);
        if (m.pending.size() >= 128) return;
        m.pending.emplace_back(text);
        if (m.history.empty() || m.history.back() != text) m.history.emplace_back(text);
        if (m.history.size() > 256) m.history.erase(m.history.begin());
    }

    void apply_pending()
    {
        if (!game::on_main_thread()) return;
        auto& m = model();
        std::deque<std::string> lines;
        { const std::lock_guard<std::mutex> lock(m.mutex); lines.swap(m.pending); }
        for (const auto& l : lines) { con_log("] %s", l.c_str()); commands::execute(l); }

        static ULONGLONG next = 0;
        if (opened() && (m.refresh.exchange(false) || GetTickCount64() >= next))
        {
            commands::rebuild_entries();
            next = GetTickCount64() + 3000;
        }
    }
}

void con_log(const char* fmt, ...)
{
    char buf[4096];
    va_list a; va_start(a, fmt); std::vsnprintf(buf, sizeof buf, fmt, a); va_end(a);
    log_write("[console] %s\n", buf);
    overlay::model().log(buf);
}
