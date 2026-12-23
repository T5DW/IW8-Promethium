#include "gsc_compiler.hpp"
#include "xsk/stdinc.hpp"
#include "xsk/gsc/common/asset.hpp"
#include "xsk/gsc/engine/iw8.hpp"
#include "xsk/utils/zlib.hpp"
#include <fstream>
#include <iterator>
#include <map>
#include <memory>

namespace gsc_compiler
{
    namespace fs = std::filesystem;
    using bytes = std::vector<xsk::u8>;

    static bool read_file(const fs::path& p, bytes& out)
    {
        std::ifstream in(p, std::ios::binary);
        if (!in) return false;
        out.assign(std::istreambuf_iterator<char>(in), {});
        return true;
    }

    struct Compiler::Impl
    {
        fs::path root;
        std::map<std::string, bytes> includes; // bytecode the compiler points into
        std::unique_ptr<xsk::gsc::iw8::context> ctx;

        void reset()
        {
            ctx = std::make_unique<xsk::gsc::iw8::context>(xsk::gsc::instance::server);
            ctx->init(xsk::gsc::build::prod, [this](const xsk::gsc::context*, const std::string& name)
                -> std::pair<xsk::gsc::buffer, bytes> { return load(name); });
        }

        std::pair<xsk::gsc::buffer, bytes> load(const std::string& name)
        {
            bytes data;
            for (const auto& p : { root / name, root / (name + ".gsc"), root / (name + ".gsh") })
                if (fs::is_regular_file(p) && read_file(p, data)) return { {}, data };
            fs::path bin = root / name;
            bin.replace_extension(".gscbin");
            if (!read_file(bin, data)) throw std::runtime_error("couldn't find include file " + name);
            xsk::gsc::asset s;
            s.deserialize(data);
            auto stack = xsk::utils::zlib::decompress(s.buffer, s.length);
            auto& code = includes[name] = std::move(s.bytecode);
            return { { code.data(), code.size() }, stack };
        }
    };

    Compiler::Compiler(fs::path root) : impl(new Impl{ std::move(root), {}, nullptr }) { impl->reset(); }
    Compiler::~Compiler() { delete impl; }

    Script Compiler::compile(const fs::path& file)
    {
        bytes source;
        if (!read_file(file, source)) throw std::runtime_error("couldn't read the file");
        try
        {
            const auto assembly = impl->ctx->compiler().compile(file.filename().string(), source);
            const auto out      = impl->ctx->assembler().assemble(*assembly);
            const auto& code    = std::get<0>(out);
            const auto& strings = std::get<1>(out);

            Script s;
            s.sourceLen = static_cast<int>(strings.size);
            s.bytecode.assign(code.data, code.data + code.size);
            const auto packed = xsk::utils::zlib::compress(bytes(strings.data, strings.data + strings.size));
            s.buffer.assign(packed.begin(), packed.end());
            return s;
        }
        catch (...)
        {
            impl->reset(); // a failed compile leaves the context half filled
            throw;
        }
    }

    unsigned Compiler::script_id(const std::string& name) const { return impl->ctx->token_id(name); }
}
