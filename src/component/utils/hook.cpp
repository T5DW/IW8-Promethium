// utils/hook.cpp - port of iw8-mod's hook library (trimmed, self-contained).
#include "hook.hpp"
#include <MinHook.h>
#include <stdexcept>
#include <vector>

namespace utils::hook
{
    namespace
    {
        // Reserve executable memory within +/-2GB of baseAddress so a 32-bit
        // relative branch can reach it (iw8-mod's AllocateSomewhereNear).
        std::uint8_t* allocate_somewhere_near(const void* base, const size_t size)
        {
            size_t offset = 0;
            while (true)
            {
                offset += size;
                auto* target = static_cast<const std::uint8_t*>(base) - offset;
                if (is_relatively_far(base, target)) return nullptr;

                auto* res = VirtualAlloc(const_cast<std::uint8_t*>(target), size,
                                         MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
                if (res)
                {
                    if (is_relatively_far(base, target)) { VirtualFree(res, 0, MEM_RELEASE); return nullptr; }
                    return static_cast<std::uint8_t*>(res);
                }
            }
        }

        void* get_memory_near(const void* address, const size_t size)
        {
            // Simple bump allocator of near pages; leaked for process lifetime.
            static std::vector<std::pair<std::uint8_t*, size_t>> pages;
            for (auto& [buf, used] : pages)
                if (!is_relatively_far(address, buf + used) && used + size <= 0x1000)
                {
                    auto* p = buf + used; used += size; return p;
                }
            auto* buf = allocate_somewhere_near(address, 0x1000);
            if (!buf) return nullptr;
            pages.emplace_back(buf, size);
            return buf;
        }

        void minhook_init()
        {
            static bool done = false;
            if (!done) { MH_Initialize(); done = true; }
        }
    }

    bool is_relatively_far(const void* pointer, const void* data, const int offset)
    {
        const std::int64_t diff = size_t(data) - (size_t(pointer) + offset);
        const auto small = std::int32_t(diff);
        return diff != std::int64_t(small);
    }

    void nop(void* place, const size_t length)
    {
        DWORD old{};
        VirtualProtect(place, length, PAGE_EXECUTE_READWRITE, &old);
        std::memset(place, 0x90, length);
        VirtualProtect(place, length, old, &old);
        FlushInstructionCache(GetCurrentProcess(), place, length);
    }
    void nop(const size_t place, const size_t length) { nop(reinterpret_cast<void*>(place), length); }

    void copy(void* place, const void* data, const size_t length)
    {
        DWORD old{};
        VirtualProtect(place, length, PAGE_EXECUTE_READWRITE, &old);
        std::memmove(place, data, length);
        VirtualProtect(place, length, old, &old);
        FlushInstructionCache(GetCurrentProcess(), place, length);
    }
    void copy(const size_t place, const void* data, const size_t length) { copy(reinterpret_cast<void*>(place), data, length); }

    void call(void* pointer, void* data)
    {
        if (is_relatively_far(pointer, data))
        {
            auto* tramp = get_memory_near(pointer, 14);
            if (!tramp) throw std::runtime_error("too far for 32-bit call");
            call(pointer, tramp);
            jump(tramp, data, true, true);
            return;
        }
        std::uint8_t buf[5];
        buf[0] = 0xE8;
        *reinterpret_cast<std::int32_t*>(&buf[1]) = std::int32_t(size_t(data) - (size_t(pointer) + 5));
        copy(pointer, buf, sizeof(buf));
    }
    void call(const size_t pointer, void* data) { call(reinterpret_cast<void*>(pointer), data); }
    void call(const size_t pointer, const size_t data) { call(pointer, reinterpret_cast<void*>(data)); }

    void jump(void* pointer, void* data, const bool use_far, const bool use_safe)
    {
        static const unsigned char jump_data[] =
            { 0x48, 0xb8, 0,0,0,0,0,0,0,0, 0xff, 0xe0 };        // mov rax,imm64 ; jmp rax
        static const unsigned char jump_data_safe[] =
            { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };             // jmp [rip+0]

        if (!use_far && is_relatively_far(pointer, data))
        {
            auto* tramp = get_memory_near(pointer, 14);
            if (!tramp) throw std::runtime_error("too far for 32-bit jump");
            jump(pointer, tramp, false, false);
            jump(tramp, data, true, true);
            return;
        }

        if (use_far)
        {
            if (use_safe)
            {
                std::uint8_t buf[sizeof(jump_data_safe) + sizeof(data)];
                std::memcpy(buf, jump_data_safe, sizeof(jump_data_safe));
                std::memcpy(buf + sizeof(jump_data_safe), &data, sizeof(data));
                copy(pointer, buf, sizeof(buf));
            }
            else
            {
                std::uint8_t buf[sizeof(jump_data)];
                std::memcpy(buf, jump_data, sizeof(jump_data));
                std::memcpy(buf + 2, &data, sizeof(data));
                copy(pointer, buf, sizeof(buf));
            }
        }
        else
        {
            std::uint8_t buf[5];
            buf[0] = 0xE9;
            *reinterpret_cast<std::int32_t*>(&buf[1]) = std::int32_t(size_t(data) - (size_t(pointer) + 5));
            copy(pointer, buf, sizeof(buf));
        }
    }
    void jump(const size_t pointer, void* data, const bool use_far, const bool use_safe) { jump(reinterpret_cast<void*>(pointer), data, use_far, use_safe); }
    void jump(const size_t pointer, const size_t data, const bool use_far, const bool use_safe) { jump(pointer, reinterpret_cast<void*>(data), use_far, use_safe); }

    detour::detour(void* place, void* target) { create(place, target); }
    detour::detour(const size_t place, void* target) { create(reinterpret_cast<void*>(place), target); }
    detour::~detour() { clear(); }

    void detour::create(void* place, void* target)
    {
        minhook_init();
        clear();
        place_ = place;
        MH_CreateHook(place_, target, &original_);
        enable();
    }
    void detour::create(const size_t place, void* target) { create(reinterpret_cast<void*>(place), target); }

    void detour::clear()
    {
        if (place_) MH_RemoveHook(place_);
        place_ = nullptr;
        original_ = nullptr;
    }
    void detour::enable() const { if (place_) MH_EnableHook(place_); }
    void detour::disable() const { if (place_) MH_DisableHook(place_); }
}
