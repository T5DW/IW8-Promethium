#include "log.hpp"
#include "version.hpp"
#include <cstdarg>
#include <cstdio>
#include <cstring>

static HANDLE g_file = INVALID_HANDLE_VALUE;
static HANDLE g_con  = INVALID_HANDLE_VALUE;

void log_open_file(HMODULE self)
{
    char path[MAX_PATH]{};
    GetModuleFileNameA(self, path, MAX_PATH);
    char* slash = std::strrchr(path, '\\');
    if (!slash || (slash - path) + 9 >= MAX_PATH) return;
    std::strcpy(slash + 1, "dgs.log");
    char prev[MAX_PATH + 8];
    std::snprintf(prev, sizeof(prev), "%s", path);
    std::strcpy(std::strrchr(prev, '.'), "_prev.log");
    MoveFileExA(path, prev, MOVEFILE_REPLACE_EXISTING);
    g_file = CreateFileA(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
}

void log_open_console()
{
    AllocConsole();
    SetConsoleTitleA(CLIENT_TITLE);
    g_con = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, nullptr,
                        OPEN_EXISTING, 0, nullptr);
}

// Unbuffered WriteFile, so the last line before a crash is always on disk.
void log_write(const char* fmt, ...)
{
    char buf[1024];
    static const ULONGLONG start = GetTickCount64();
    const ULONGLONG ms = GetTickCount64() - start;
    const int head = std::snprintf(buf, sizeof(buf), "%4llu.%03llu ", ms / 1000, ms % 1000);
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf + head, sizeof(buf) - head, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    n += head;
    if (n >= (int)sizeof(buf)) n = sizeof(buf) - 1;
    DWORD w = 0;
    if (g_file != INVALID_HANDLE_VALUE) WriteFile(g_file, buf, n, &w, nullptr);
    if (g_con  != INVALID_HANDLE_VALUE) WriteFile(g_con,  buf, n, &w, nullptr);
}
