#pragma once
#include <cstdint>
#include <functional>
namespace overlay {
inline bool capture_game_input(bool open,std::uintptr_t caller,std::uintptr_t base,std::uintptr_t size){return open&&base&&caller>=base&&caller-base<size;}
void install_input_capture(const std::function<void(void*,void*,void**)>& add);
}
