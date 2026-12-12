// Startup patches: SkipIntro (logos) and AutoLoadOnStart (save prompts).
// The intro movies are skipped in hooks_movie.cpp.
//
// Boot scene (scene 5), sub-states [edi+20h], jump table:
//   3  open the autosave notice           5  wait for it, then start the
//                                            save-system check -> 4
//   17 push scene 7 (Bandai Namco logo)   19 replace with scene 8 (Koei Tecmo
//                                            logo -> Omega movie -> 29/p0=9)
// Scene 7 must run: it is CStateDLCCheck, which loads the DLC (extra
// costumes, scenarios) in a background task while the logo shows. Skipping
// it leaves DLC costumes as empty entries in the Crew gallery. So SkipIntro
// only makes sub-state 19 go to scene 29/p0=9 (title) instead of scene 8.
// Save system ([0x8C92BC]) load, steps [esi+28h]:
//   1  save exists: open "Do you want to load the game?" -> 2 (Yes -> 3)
//   6  result message per operation type (load: "Loading complete") -> 7
//   8  done
#include "common.hpp"

namespace {
// Boot scene update: mov eax,[edi+20h]; cmp eax,13h; ja ...; mov esi,[...]; jmp [eax*4+table]
constexpr const char* kBootDispatch = "8B 47 20 83 F8 13 0F 87 ?? ?? ?? ?? 8B 35 ?? ?? ?? ?? FF 24 85 ?? ?? ?? ??";
constexpr size_t kBootTable = 21;

// Sub-state 3: lea ecx,[edi+8D0h]; call InitWindow
constexpr const char* kBoot3 = "8D 8F D0 08 00 00 E8";
// Sub-state 5 after the notice closed: push ecx; mov ecx,[save]; push ...; push 5; call StartOp
constexpr size_t kBoot5AfterNotice = 0x1F;
constexpr const char* kBoot5Tail = "51 8B 0D ?? ?? ?? ?? 68 ?? ?? ?? ?? 6A 05 E8";

// Sub-state 19: if (next >= 42) { next = 8; state = 0; } push 0 x4 (p3..p0); mov ecx,sceneMgr; call SetParams
constexpr const char* kBoot19 =
    "83 3D ?? ?? ?? ?? 2A 7C 14 C7 05 ?? ?? ?? ?? 08 00 00 00 C7 05 ?? ?? ?? ?? 00 00 00 00 6A 00 6A 00 6A 00 6A 00 B9 ?? ?? ?? ?? E8";
constexpr size_t kBoot19Scene = 15; // imm32 8
constexpr size_t kBoot19P0 = 36;    // imm8 of the last push (p0)
// The same code with the scene and p0 left open: matches before and after
// SkipIntro has patched them.
constexpr const char* kBoot19Any =
    "83 3D ?? ?? ?? ?? 2A 7C 14 C7 05 ?? ?? ?? ?? ?? 00 00 00 C7 05 ?? ?? ?? ?? 00 00 00 00 6A 00 6A 00 6A 00 6A ?? B9 ?? ?? ?? ?? E8";
constexpr size_t kBoot19Mgr = 38;   // imm32 of "mov ecx,sceneMgr"
constexpr size_t kMgrCurrent = 0x0C; // scene manager: current scene
constexpr uint8_t kSceneLoad = 29, kSceneTitle = 9;

// Save system step 1, load: if (type == 1) { if (slot exists) { open prompt; step = 2 } ... }
constexpr const char* kLoadPrompt =
    "83 F8 01 0F 85 ?? ?? ?? ?? 8B 47 30 69 C0 04 05 00 00 83 BC 38 ?? ?? ?? ?? 00 74 ?? 6A 00 6A 00 8D 4F 34 E8";
constexpr size_t kLoadPromptOpen = 28; // "6A 00 6A 00 8D 4F 34 E8": open the prompt window
constexpr size_t kLoadPromptEnd = 0x4F; // "mov [edi+28h],2" then the function epilogue
constexpr const char* kLoadPromptEndBytes = "C7 47 28 02 00 00 00 5F 5E 8B E5 5D C3";
constexpr size_t kLoadPromptEpilogue = 0x56;

// Save system step 6: mov eax,[edi+8]; cmp eax,4; ja done; jmp [eax*4+table]
constexpr const char* kResultDispatch = "8B 47 08 83 F8 04 0F 87 ?? ?? ?? ?? FF 24 85 ?? ?? ?? ??";
constexpr const char* kResultDone = "C7 47 28 08 00 00 00";  // step = 8
constexpr const char* kResultLoad = "8D 8F 90 04 00 00 E8";  // lea ecx,[edi+490h]; call InitWindow

uint8_t** BootTable() {
    static uint8_t** table = [] {
        uint8_t* d = FindUnique(".text", kBootDispatch);
        return d ? *reinterpret_cast<uint8_t***>(d + kBootTable) : nullptr;
    }();
    return table;
}

// jmp short from `from` (2 bytes) to `to`, if in range.
bool JmpShort(uint8_t* from, const uint8_t* to) {
    const ptrdiff_t rel = to - (from + 2);
    if (rel < -128 || rel > 127) return false;
    const uint8_t jmp[2] = { 0xEB, static_cast<uint8_t>(static_cast<int8_t>(rel)) };
    return WriteBytes(from, jmp, 2);
}
} // namespace

namespace hooks {
// The game cannot rebuild its display while it is starting up (boot scene,
// DLC check, loading the title): Reset fails and the game ends. Done once
// the title scene (9) has been current.
bool StartupDone() {
    static bool done = false;
    static const volatile int32_t* current = [] () -> const volatile int32_t* {
        uint8_t** table = BootTable();
        if (!table || !MatchAt(table[19], kBoot19Any)) {
            spdlog::warn("Display: scene manager not found; live display changes are not held back during startup");
            return nullptr;
        }
        auto mgr = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(*reinterpret_cast<uint32_t*>(table[19] + kBoot19Mgr)));
        return reinterpret_cast<const volatile int32_t*>(mgr + kMgrCurrent);
    }();
    if (!done && (!current || *current == kSceneTitle)) {
        done = true;
        spdlog::info("Display: title screen reached, live display changes apply at once");
    }
    return done;
}

void PatchSkipLogos() {
    static bool done = false;
    if (done || !g_cfg.skipIntro) return;
    done = true;

    uint8_t** table = BootTable();
    if (!table) { spdlog::error("SkipIntro: boot scene not found, logo not skipped"); return; }
    uint8_t* s19 = table[19];
    if (!MatchAt(s19, kBoot19)) {
        spdlog::error("SkipIntro: boot scene code differs, logo not skipped");
        return;
    }
    const uint32_t scene = kSceneLoad;
    if (!WriteBytes(s19 + kBoot19Scene, &scene, 4) || !WriteBytes(s19 + kBoot19P0, &kSceneTitle, 1)) {
        spdlog::error("SkipIntro: patch failed ({})", GetLastError());
        return;
    }
    spdlog::info("SkipIntro: startup logos skipped (the DLC check stays)");
}

void PatchAutoLoad() {
    static bool done = false;
    if (done || !g_cfg.autoLoadOnStart) return;
    done = true;

    // Look everything up first, so either all three prompts go or none.
    uint8_t** table = BootTable();
    uint8_t* s3 = table ? table[3] : nullptr;
    uint8_t* afterNotice = table ? table[5] + kBoot5AfterNotice : nullptr;
    uint8_t* prompt = FindUnique(".text", kLoadPrompt);
    uint8_t* result = FindUnique(".text", kResultDispatch);
    uint8_t** resultTable = result ? *reinterpret_cast<uint8_t***>(result + 15) : nullptr;
    uint8_t* resultDone = result ? result + 12 + *reinterpret_cast<int32_t*>(result + 8) : nullptr;

    if (!MatchAt(s3, kBoot3) || !MatchAt(afterNotice, kBoot5Tail) || !prompt ||
        !MatchAt(prompt + kLoadPromptEnd, kLoadPromptEndBytes) || !resultTable ||
        !MatchAt(resultDone, kResultDone) || !MatchAt(resultTable[1], kResultLoad)) {
        spdlog::error("AutoLoadOnStart: code not found or differs, prompts not skipped");
        return;
    }

    // Load prompt: step = 3 (what "Yes" does), then leave through the epilogue.
    uint8_t* open = prompt + kLoadPromptOpen;
    const ptrdiff_t rel = (prompt + kLoadPromptEpilogue) - (open + 9);
    const uint8_t yes[9] = { 0xC7, 0x47, 0x28, 0x03, 0x00, 0x00, 0x00, 0xEB, static_cast<uint8_t>(rel) };
    if (rel < 0 || rel > 127 || !WriteBytes(open, yes, sizeof(yes)) ||
        !WriteBytes(&resultTable[1], &resultDone, sizeof(resultDone)) || // "Loading complete" -> step 8
        !JmpShort(s3, afterNotice)) {                                    // autosave notice
        spdlog::error("AutoLoadOnStart: patch failed ({})", GetLastError());
        return;
    }
    spdlog::info("AutoLoadOnStart: save prompts skipped (autosave notice, load prompt, loading complete)");
}
} // namespace hooks
