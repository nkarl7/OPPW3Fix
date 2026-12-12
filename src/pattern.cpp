#include "common.hpp"
#include <cstring>
#include <vector>

// [begin, end) of the named section of the exe in memory.
static bool SectionRange(const char* section, uint8_t*& begin, uint8_t*& end) {
    auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    const size_t nameLen = std::strlen(section);
    if (nameLen > 8) return false;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (std::memcmp(sec->Name, section, nameLen) != 0 || (nameLen < 8 && sec->Name[nameLen] != 0)) continue;
        begin = base + sec->VirtualAddress;
        end = begin + sec->Misc.VirtualSize;
        return true;
    }
    return false;
}

uint8_t* FindUnique(const char* section, const void* pat, size_t size, size_t align) {
    uint8_t *begin, *end;
    if (!SectionRange(section, begin, end)) return nullptr;
    uint8_t* found = nullptr;
    for (uint8_t* p = begin; p + size <= end; p += align) {
        if (std::memcmp(p, pat, size) != 0) continue;
        if (found) return nullptr; // ambiguous
        found = p;
    }
    return found;
}

// "8B 47 ?? 83" -> bytes + mask. Returns false on a malformed pattern.
static bool ParsePattern(const char* text, std::vector<uint8_t>& bytes, std::vector<bool>& mask) {
    auto hex = [](char c) {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    for (const char* p = text; *p;) {
        if (*p == ' ') { ++p; continue; }
        if (p[0] == '?' && p[1] == '?') { bytes.push_back(0); mask.push_back(false); p += 2; continue; }
        int hi = hex(p[0]), lo = p[1] ? hex(p[1]) : -1;
        if (hi < 0 || lo < 0) return false;
        bytes.push_back(static_cast<uint8_t>(hi * 16 + lo));
        mask.push_back(true);
        p += 2;
    }
    return !bytes.empty();
}

static bool Matches(const uint8_t* at, const std::vector<uint8_t>& b, const std::vector<bool>& m) {
    for (size_t i = 0; i < b.size(); ++i)
        if (m[i] && at[i] != b[i]) return false;
    return true;
}

bool MatchAt(const uint8_t* at, const char* pattern) {
    std::vector<uint8_t> b; std::vector<bool> m;
    return at && ParsePattern(pattern, b, m) && Matches(at, b, m);
}

uint8_t* FindUnique(const char* section, const char* pattern) {
    std::vector<uint8_t> b; std::vector<bool> m;
    uint8_t *begin, *end;
    if (!ParsePattern(pattern, b, m) || !SectionRange(section, begin, end)) return nullptr;
    uint8_t* found = nullptr;
    for (uint8_t* p = begin; p + b.size() <= end; ++p) {
        if (!Matches(p, b, m)) continue;
        if (found) return nullptr; // ambiguous
        found = p;
    }
    return found;
}

std::vector<uint8_t*> FindAll(const char* section, const char* pattern) {
    std::vector<uint8_t*> hits;
    std::vector<uint8_t> b; std::vector<bool> m;
    uint8_t *begin, *end;
    if (!ParsePattern(pattern, b, m) || !SectionRange(section, begin, end)) return hits;
    for (uint8_t* p = begin; p + b.size() <= end; ++p)
        if (Matches(p, b, m)) hits.push_back(p);
    return hits;
}

bool WriteBytes(void* dst, const void* src, size_t size) {
    DWORD old;
    if (!VirtualProtect(dst, size, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(dst, src, size);
    VirtualProtect(dst, size, old, &old);
    FlushInstructionCache(GetCurrentProcess(), dst, size);
    return true;
}
