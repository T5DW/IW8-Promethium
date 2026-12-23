// utils/hook.hpp - self-contained port of the iw8-mod hook library, exposing the
// familiar utils::hook::jump / call / set / nop / detour API. Backed by MinHook
// (for detours) and the same far-jump trampoline scheme iw8-mod uses.
#pragma once
#include <windows.h>
#include <cstdint>
#include <cstddef>
#include <cstring>

namespace utils::hook
{
    // True if `data` can't be reached from `pointer` with a 32-bit relative branch.
    bool is_relatively_far(const void* pointer, const void* data, int offset = 5);

    void nop(void* place, size_t length);
    void nop(std::size_t place, size_t length);

    void copy(void* place, const void* data, size_t length);
    void copy(std::size_t place, const void* data, size_t length);

    void call(void* pointer, void* data);
    void call(std::size_t pointer, void* data);
    void call(std::size_t pointer, std::size_t data);

    // Overwrite the prologue at `pointer` with a branch to `data`.
    void jump(void* pointer, void* data, bool use_far = false, bool use_safe = false);
    void jump(std::size_t pointer, void* data, bool use_far = false, bool use_safe = false);
    void jump(std::size_t pointer, std::size_t data, bool use_far = false, bool use_safe = false);

    template <typename T>
    static void set(void* place, T value)
    {
        copy(place, &value, sizeof(value));
    }
    template <typename T>
    static void set(std::size_t place, T value)
    {
        set<T>(reinterpret_cast<void*>(place), value);
    }

    template <typename T, typename... Args>
    static T invoke(std::size_t func, Args... args)
    {
        return reinterpret_cast<T(*)(Args...)>(func)(args...);
    }
    template <typename T, typename... Args>
    static T invoke(void* func, Args... args)
    {
        return reinterpret_cast<T(*)(Args...)>(func)(args...);
    }

    // MinHook-backed detour: keeps the original callable via get()/invoke().
    class detour
    {
    public:
        detour() = default;
        detour(void* place, void* target);
        detour(std::size_t place, void* target);
        ~detour();

        detour(const detour&) = delete;
        detour& operator=(const detour&) = delete;

        void create(void* place, void* target);
        void create(std::size_t place, void* target);
        void clear();

        void enable() const;
        void disable() const;

        template <typename T = void*>
        T get() const { return static_cast<T>(original_); }

        template <typename T, typename... Args>
        T invoke(Args... args) const
        {
            return reinterpret_cast<T(*)(Args...)>(original_)(args...);
        }

    private:
        void* place_ = nullptr;
        void* original_ = nullptr;
    };
}
