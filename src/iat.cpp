#include "iat.hpp"
#include "common.hpp"

void* HookImport(const char* dll, const char* func, void* replacement) {
    auto base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return nullptr;

    // Fallback match by address, in case the name table is missing.
    HMODULE mod = GetModuleHandleA(dll);
    void* expected = mod ? reinterpret_cast<void*>(GetProcAddress(mod, func)) : nullptr;

    for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<char*>(base + imp->Name), dll) != 0) continue;
        auto iat = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        auto names = imp->OriginalFirstThunk
            ? reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk) : nullptr;
        for (int i = 0; iat[i].u1.Function; ++i) {
            bool match = false;
            if (names && !IMAGE_SNAP_BY_ORDINAL(names[i].u1.Ordinal)) {
                auto byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names[i].u1.AddressOfData);
                match = strcmp(reinterpret_cast<char*>(byName->Name), func) == 0;
            } else if (expected) {
                match = reinterpret_cast<void*>(iat[i].u1.Function) == expected;
            }
            if (!match) continue;

            void** slot = reinterpret_cast<void**>(&iat[i].u1.Function);
            void* orig = *slot;
            DWORD old;
            VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old);
            *slot = replacement;
            VirtualProtect(slot, sizeof(void*), old, &old);
            spdlog::debug("IAT: {}!{} {} -> {}", dll, func, orig, replacement);
            return orig;
        }
    }
    spdlog::warn("IAT: {}!{} not found in oppw3.exe imports", dll, func);
    return nullptr;
}
