#include "common.hpp"
#include "overlay.hpp"
#include "input_capture.hpp"
#ifdef _MSC_VER
#include <intrin.h>
#define CONSOLE_CALLER _ReturnAddress()
#else
#define CONSOLE_CALLER __builtin_return_address(0)
#endif
namespace overlay {
namespace {
std::uintptr_t game_base=0,game_size=0;
decltype(&GetAsyncKeyState) async_state=nullptr;
decltype(&GetKeyState) key_state=nullptr;
decltype(&GetKeyboardState) keyboard_state=nullptr;
decltype(&GetRawInputData) raw_data=nullptr;
decltype(&GetRawInputBuffer) raw_buffer=nullptr;
bool blocked(void* caller){return capture_game_input(opened(),reinterpret_cast<std::uintptr_t>(caller),game_base,game_size);}
SHORT WINAPI async_hook(int key){return blocked(CONSOLE_CALLER)?0:async_state(key);}
SHORT WINAPI key_hook(int key){return blocked(CONSOLE_CALLER)?0:key_state(key);}
BOOL WINAPI keyboard_hook(PBYTE state){const auto result=keyboard_state(state);if(result&&state&&blocked(CONSOLE_CALLER))std::memset(state,0,256);return result;}
UINT WINAPI data_hook(HRAWINPUT input,UINT command,LPVOID data,PUINT size,UINT header){
    const bool capture=command==RID_INPUT&&blocked(CONSOLE_CALLER);const auto result=raw_data(input,command,data,size,header);
    if(capture&&result!=UINT(-1)){if(data&&result)std::memset(data,0,result);if(size)*size=0;return 0;}return result;
}
UINT WINAPI buffer_hook(PRAWINPUT data,PUINT size,UINT header){
    const bool capture=blocked(CONSOLE_CALLER);const auto result=raw_buffer(data,size,header);
    if(capture&&result!=UINT(-1)){if(size)*size=0;return 0;}return result;
}
}
void install_input_capture(const std::function<void(void*,void*,void**)>& add){
    game_base=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(game_base);const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(game_base+dos->e_lfanew);game_size=nt->OptionalHeader.SizeOfImage;
    const auto user=GetModuleHandleW(L"user32.dll");
    const auto hook=[&](const char* name,void* detour,void** original){auto* target=reinterpret_cast<void*>(GetProcAddress(user,name));if(!target)throw std::runtime_error("Console input API unavailable");add(target,detour,original);};
    hook("GetAsyncKeyState",reinterpret_cast<void*>(&async_hook),reinterpret_cast<void**>(&async_state));
    hook("GetKeyState",reinterpret_cast<void*>(&key_hook),reinterpret_cast<void**>(&key_state));
    hook("GetKeyboardState",reinterpret_cast<void*>(&keyboard_hook),reinterpret_cast<void**>(&keyboard_state));
    hook("GetRawInputData",reinterpret_cast<void*>(&data_hook),reinterpret_cast<void**>(&raw_data));
    hook("GetRawInputBuffer",reinterpret_cast<void*>(&buffer_hook),reinterpret_cast<void**>(&raw_buffer));
}
}
