#pragma once
#include <windows.h>
namespace overlay {
// One latch for ` shared by raw input, window messages and polling, so a single
// press seen by several of them toggles the console once.
class ToggleKeys {
    bool down=false;ULONGLONG last=0;
public:
    bool event(unsigned key,bool pressed,bool& change){
        change=false;if(key!=VK_OEM_3)return false;
        const auto now=GetTickCount64();
        change=pressed&&!down&&now-last>=120;if(change)last=now;
        down=pressed;return true;
    }
    void reset(){down=false;}
};
// Scan code 0x29 is the key under Esc on every keyboard layout.
inline unsigned normalize_console_key(unsigned key,unsigned scan){return (scan&0xFF)==0x29?VK_OEM_3:key;}
}
