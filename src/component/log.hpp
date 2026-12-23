// log.hpp - logs to dgs.log (next to this DLL) and, once opened, a console.
#pragma once
#include <windows.h>

void log_open_file(HMODULE self); // safe to call from DllMain
void log_open_console();          // call later, off the loader lock
void log_write(const char* fmt, ...);

#define LOG(fmt, ...) log_write("[dgs] " fmt "\n", ##__VA_ARGS__)
