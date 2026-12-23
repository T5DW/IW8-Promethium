#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>

namespace iat
{
    // Replace one entry in the exe's import table. Data only, no game code.
    inline bool hook(const char* dll, const char* func, void* replacement, void** original)
    {
        auto* base = reinterpret_cast<std::uint8_t*>(GetModuleHandleA(nullptr));
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (!dir.VirtualAddress) return false;
        for (auto* d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d)
        {
            if (!d->OriginalFirstThunk || lstrcmpiA(reinterpret_cast<char*>(base + d->Name), dll) != 0) continue;
            auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->OriginalFirstThunk);
            auto* iat   = reinterpret_cast<IMAGE_THUNK_DATA*>(base + d->FirstThunk);
            for (; names->u1.AddressOfData; ++names, ++iat)
            {
                if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
                auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
                if (std::strcmp(reinterpret_cast<char*>(ibn->Name), func) != 0) continue;
                DWORD old = 0;
                if (!VirtualProtect(iat, sizeof(*iat), PAGE_READWRITE, &old)) return false;
                *original = reinterpret_cast<void*>(iat->u1.Function);
                iat->u1.Function = reinterpret_cast<ULONGLONG>(replacement);
                VirtualProtect(iat, sizeof(*iat), old, &old);
                return true;
            }
        }
        return false;
    }
}
