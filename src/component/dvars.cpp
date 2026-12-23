#include "dvars.hpp"
#include <cfloat>
#include <climits>
#include <cstdio>
#include <cstring>
#include <unordered_map>

namespace dvars
{
    extern const char k_real[], k_plain[], k_hidden[]; // dvar_names.cpp

    namespace
    {
        std::string lower(std::string_view s)
        {
            std::string r(s);
            for (auto& c : r) if (c >= 'A' && c <= 'Z') c += 32;
            return r;
        }

        // The hash dvar_t::checksum holds, taken over the internal (hidden/plain) name.
        std::uint32_t registry_hash(std::string_view name)
        {
            std::uint32_t h = 0xDEADDEAD;
            for (const char c : lower(name)) h = (h * 0x1000193u) ^ static_cast<std::uint8_t>(c);
            return h;
        }

        template <class F> void lines(const char* p, F&& f)
        {
            while (*p) { const char* e = std::strchr(p, '\n'); f(std::string_view(p, e - p)); p = e + 1; }
        }

        const std::unordered_map<std::uint32_t, Name>& names()
        {
            static const auto map = [] {
                std::unordered_map<std::uint32_t, Name> m;
                m.reserve(9000);
                lines(k_real,   [&](std::string_view s) { auto h = hide(s); m.try_emplace(registry_hash(h), Name{ std::string(s), h, true }); });
                lines(k_plain,  [&](std::string_view s) { m.try_emplace(registry_hash(s), Name{ std::string(s), std::string(s), true }); });
                lines(k_hidden, [&](std::string_view s) { m.try_emplace(registry_hash(s), Name{ std::string(s), std::string(s), false }); });
                return m;
            }();
            return map;
        }

        // The plain copies: current at 0x10, latched at 0x30, reset at 0x50, domain at 0x70.
        const std::uint8_t* at(const iw8::dvar_t* d, int off) { return reinterpret_cast<const std::uint8_t*>(d) + off; }
        template <class T> T rd(const std::uint8_t* p) { T v; std::memcpy(&v, p, sizeof v); return v; }

        std::string num(float f)
        {
            char b[48]; std::snprintf(b, sizeof b, "%.6g", f);
            return b;
        }

        // Never trust a pointer read out of a dvar: some are only valid in certain modes.
        bool safe_string(const char* p, std::string& out, std::size_t limit = 1024)
        {
            out.clear();
            if (!p) return true;
            char buf[128];
            while (out.size() < limit)
            {
                const auto addr = reinterpret_cast<std::uintptr_t>(p) + out.size();
                SIZE_T want = sizeof buf, got = 0;
                const SIZE_T page = 0x1000 - (addr & 0xFFF);
                if (want > page) want = page;
                if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(addr), buf, want, &got) || !got) return false;
                const char* z = static_cast<const char*>(std::memchr(buf, 0, got));
                out.append(buf, z ? z - buf : got);
                if (z) return true;
            }
            return true;
        }

        std::string enum_text(const iw8::dvar_t* d, int index)
        {
            const int count = rd<int>(at(d, 0x70));
            const auto* list = rd<const char* const*>(at(d, 0x78));
            const char* s = nullptr; SIZE_T got = 0;
            std::string out;
            if (index >= 0 && index < count && list &&
                ReadProcessMemory(GetCurrentProcess(), list + index, &s, sizeof s, &got) && s && safe_string(s, out, 256))
                return out;
            return std::to_string(index);
        }

        std::string value(const iw8::dvar_t* d, int off)
        {
            const auto* v = at(d, off);
            switch (d->type)
            {
            case BOOL:   return *v ? "1" : "0";
            case INT:    return std::to_string(rd<std::int32_t>(v));
            case INT64:  return std::to_string(rd<std::int64_t>(v));
            case UINT64: return std::to_string(rd<std::uint64_t>(v));
            case ENUM:   return enum_text(d, rd<std::int32_t>(v));
            case STRING: { std::string s; return safe_string(rd<const char*>(v), s) ? s : "<unreadable>"; }
            case COLOR:
            {
                std::string s;
                for (int i = 0; i < 4; ++i) s += (i ? " " : "") + num(v[i] / 255.0f);
                return s;
            }
            case FLOAT: case VEC2: case VEC3: case VEC4: case COLOR_VEC3:
            {
                const int n = d->type == COLOR_VEC3 ? 3 : d->type;
                std::string s;
                for (int i = 0; i < n; ++i) s += (i ? " " : "") + num(rd<float>(v + 4 * i));
                return s;
            }
            }
            return "?";
        }
    }

    std::string hide(std::string_view real)
    {
        std::uint32_t h = 0x0975BEC1u;
        for (const char c : lower(real)) h = (h ^ static_cast<std::uint8_t>(c)) * 0x9AC4E68Du;
        h *= 0x9AC4E68Du; // the terminating NUL is hashed too
        std::string s = std::to_string(h);
        for (auto& c : s) c = static_cast<char>('K' + (c - '0'));
        return s;
    }

    iw8::dvar_t* find(std::string_view name)
    {
        if (!game::Dvar_FindVarByName || name.empty() || name.size() > 200) return nullptr;
        if (auto* d = game::Dvar_FindVarByName(hide(name).c_str())) return d;
        return game::Dvar_FindVarByName(std::string(name).c_str());
    }

    std::string internal_name(std::string_view name)
    {
        const std::string plain(name), hidden = hide(name);
        if (game::Dvar_FindVarByName)
        {
            if (game::Dvar_FindVarByName(hidden.c_str())) return hidden;
            if (game::Dvar_FindVarByName(plain.c_str())) return plain;
        }
        // Not registered yet: use the hidden form if the exe contains it.
        const auto it = names().find(registry_hash(hidden));
        return it != names().end() && it->second.internal == hidden ? hidden : plain;
    }

    std::vector<iw8::dvar_t*> all()
    {
        std::vector<iw8::dvar_t*> out;
        const auto& r = game::dvarRegistry;
        if (!r.pool) return out;
        InterlockedIncrement(r.readers);
        for (int spin = 0; *r.writer; ++spin)
        {
            if (spin > 200) { InterlockedDecrement(r.readers); return out; }
            Sleep(0);
        }
        out.reserve(8192);
        for (int b = 0; b < game::DvarRegistry::BUCKETS; ++b)
            for (std::uint16_t i = r.buckets[b]; i != 0xFFFF && out.size() < 0xFFFF; i = r.pool[i].hashNext)
                out.push_back(&r.pool[i]);
        InterlockedDecrement(r.readers);
        return out;
    }

    const Name* name_of(const iw8::dvar_t* d)
    {
        const auto it = names().find(d->checksum);
        return it == names().end() ? nullptr : &it->second;
    }

    bool is_known(std::string_view name)
    {
        const auto n = lower(name);
        for (const auto h : { registry_hash(hide(n)), registry_hash(n) })
            if (const auto it = names().find(h); it != names().end() && it->second.named && it->second.shown == n) return true;
        return false;
    }

    std::vector<std::string> unregistered()
    {
        std::vector<std::string> out;
        for (const auto& [hash, n] : names())
            if (n.named && game::Dvar_FindVarByName && !game::Dvar_FindVarByName(n.internal.c_str())) out.push_back(n.shown);
        return out;
    }

    std::string current(const iw8::dvar_t* d) { return value(d, 0x10); }
    std::string reset(const iw8::dvar_t* d)   { return value(d, 0x50); }

    const char* type_name(const iw8::dvar_t* d)
    {
        static const char* const n[] = { "bool", "float", "vec2", "vec3", "vec4", "int", "int64", "uint64", "enum", "string", "color", "color3" };
        return d->type < TYPE_COUNT ? n[d->type] : "unknown";
    }

    std::string domain(const iw8::dvar_t* d, std::vector<std::string>* values)
    {
        const auto* p = at(d, 0x70);
        const auto range = [](std::string lo, std::string hi, bool hasLo, bool hasHi) {
            if (hasLo && hasHi) return " from " + lo + " to " + hi;
            if (hasLo) return " " + lo + " or bigger";
            if (hasHi) return " " + hi + " or smaller";
            return std::string();
        };
        switch (d->type)
        {
        case BOOL: return "Domain is 0 or 1";
        case FLOAT: case VEC2: case VEC3: case VEC4: case COLOR_VEC3:
        {
            const float lo = rd<float>(p), hi = rd<float>(p + 4);
            const auto r = range(num(lo), num(hi), lo > -FLT_MAX, hi < FLT_MAX);
            if (d->type == FLOAT) return "Domain is any number" + r;
            if (d->type == COLOR_VEC3) return "Domain is any 3-component color" + r;
            return "Domain is any " + std::to_string(d->type) + "D vector" + (r.empty() ? "" : " with components" + r);
        }
        case INT:
        {
            const int lo = rd<int>(p), hi = rd<int>(p + 4);
            return "Domain is any integer" + range(std::to_string(lo), std::to_string(hi), lo != INT_MIN, hi != INT_MAX);
        }
        case INT64:  return "Domain is any integer" + range(std::to_string(rd<std::int64_t>(p)), std::to_string(rd<std::int64_t>(p + 8)), true, true);
        case UINT64: return "Domain is any integer" + range(std::to_string(rd<std::uint64_t>(p)), std::to_string(rd<std::uint64_t>(p + 8)), true, true);
        case ENUM:
        {
            std::string s = "Domain is one of the following:";
            const int n = rd<int>(p);
            for (int i = 0; i < n && i < 64; ++i)
            {
                const auto t = enum_text(d, i);
                if (values) values->push_back(t);
                s += "\n  " + std::to_string(i) + ": " + t;
            }
            return s;
        }
        case STRING: return "Domain is any text";
        case COLOR:  return "Domain is any 4-component color, in RGBA format";
        }
        return "Unknown type";
    }

    bool set(iw8::dvar_t* d, const std::string& text)
    {
        if (!d || !game::Dvar_SetFromString) return false;
        constexpr int SOURCE_INTERNAL = 0; // skips the read-only, cheat and latch checks
        game::Dvar_SetFromString(d, text.c_str(), SOURCE_INTERNAL);
        return true;
    }
}
