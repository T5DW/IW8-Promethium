#pragma once
#include <string>
#include <string_view>
namespace overlay {
void install();        // every frame; hooks DX12 on the first call, then polls `
void apply_pending();  // every frame; runs queued commands on the game's thread
void submit(std::string_view text);
bool opened();
void toggle();
}
