// gsc_compiler.hpp - turns .gsc source into bytecode with xensik's gsc-tool (IW8, GPLv3).
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace gsc_compiler
{
    struct Script
    {
        int               sourceLen = 0;  // uncompressed size of `buffer`
        std::vector<char> buffer;         // compressed strings
        std::vector<char> bytecode;
    };

    // One per batch. Files named by #include are looked up under `root`.
    class Compiler
    {
    public:
        explicit Compiler(std::filesystem::path root);
        ~Compiler();
        Compiler(const Compiler&) = delete;
        Compiler& operator=(const Compiler&) = delete;

        // Throws std::exception with the file, line and reason if the source is wrong.
        Script compile(const std::filesystem::path& file);

        // The game knows its own script names by number: "scripts/mp/playercards" is 1892.
        // Returns 0 for a name it has no number for.
        unsigned script_id(const std::string& name) const;

    private:
        struct Impl;
        Impl* impl;
    };
}
