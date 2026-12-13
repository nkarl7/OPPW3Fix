// Unit tests: the parts of the mod that don't need the game (ini reading and
// writing, key names, pattern scanning). Built as a 32-bit console program
// that compiles config.cpp and pattern.cpp unchanged; run by CTest and CI.
#include "common.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <vector>

// Globals the tested files expect (defined elsewhere in the mod).
HWND g_hwnd = nullptr;

namespace {
int g_failures = 0;
int g_checks = 0;
const char* g_test = "";

#define CHECK(cond)                                                                          \
    do {                                                                                     \
        ++g_checks;                                                                          \
        if (!(cond)) {                                                                       \
            ++g_failures;                                                                    \
            std::printf("FAIL %s (%s:%d): %s\n", g_test, __FILE__, __LINE__, #cond);         \
        }                                                                                    \
    } while (0)
#define CHECK_EQ(a, b)                                                                       \
    do {                                                                                     \
        ++g_checks;                                                                          \
        if (!((a) == (b))) {                                                                 \
            ++g_failures;                                                                    \
            std::ostringstream os_;                                                          \
            os_ << (a) << " != " << (b);                                                     \
            std::printf("FAIL %s (%s:%d): %s == %s (%s)\n", g_test, __FILE__, __LINE__, #a, #b, \
                        os_.str().c_str());                                                  \
        }                                                                                    \
    } while (0)

std::vector<std::pair<const char*, std::function<void()>>>& Tests() {
    static std::vector<std::pair<const char*, std::function<void()>>> t;
    return t;
}
struct Register {
    Register(const char* name, std::function<void()> fn) { Tests().emplace_back(name, std::move(fn)); }
};
#define TEST(name) \
    static void name(); \
    static Register reg_##name(#name, name); \
    static void name()

// A scratch folder per run, removed at the end.
std::filesystem::path Scratch() {
    static std::filesystem::path dir = [] {
        auto d = std::filesystem::temp_directory_path() / ("oppw3fix_tests_" + std::to_string(GetCurrentProcessId()));
        std::filesystem::create_directories(d);
        return d;
    }();
    return dir;
}
std::filesystem::path TempIni(const char* name, const std::string& text) {
    auto p = Scratch() / name;
    std::ofstream(p, std::ios::binary) << text;
    return p;
}
std::string ReadFile(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
Config Read(const std::string& text) {
    Config c;
    ReadConfig(TempIni("read.ini", text).wstring(), c);
    return c;
}
} // namespace

// ---- ini reading ------------------------------------------------------------

// No file: the built-in defaults, which must match the Config struct's.
TEST(DefaultsMatchStruct) {
    Config c;
    ReadConfig((Scratch() / "missing.ini").wstring(), c);
    const Config d;
    CHECK_EQ(c.width, d.width);
    CHECK_EQ(c.height, d.height);
    CHECK_EQ(c.borderless, d.borderless);
    CHECK_EQ(c.nativeResolution, d.nativeResolution);
    CHECK_EQ(c.anisotropy, d.anisotropy);
    CHECK_EQ(c.shadowResolution, d.shadowResolution);
    CHECK(c.antiAliasing == d.antiAliasing);
    CHECK_EQ(c.frameRate, d.frameRate);
    CHECK_EQ(c.skipIntro, d.skipIntro);
    CHECK_EQ(c.autoLoadOnStart, d.autoLoadOnStart);
    CHECK_EQ(c.enableAltF4, d.enableAltF4);
    CHECK_EQ(c.enableWinKey, d.enableWinKey);
    CHECK_EQ(c.menuKey, d.menuKey);
    CHECK_EQ(c.showWelcome, d.showWelcome);
    CHECK_EQ(c.skipPlaceholders, d.skipPlaceholders);
    CHECK_EQ(c.logMovies, d.logMovies);
    CHECK_EQ(c.logRenderTargets, d.logRenderTargets);
    CHECK_EQ(c.verbose, d.verbose);
}

// Every setting is read: each one set away from its default.
TEST(EverySettingIsRead) {
    Config c = Read(R"([Display]
Width = 1920
Height = 1080
Borderless = false
NativeResolution = false
[Graphics]
Anisotropy = 8
ShadowResolution = 2048
AntiAliasing = Off
FrameRate = 144
[Startup]
SkipIntro = false
AutoLoadOnStart = false
[Movies]
SkipPlaceholders = false
LogMovies = false
[Keyboard]
EnableAltF4 = false
EnableWinKey = false
[Overlay]
MenuKey = Insert
ShowWelcome = false
[Debug]
LogRenderTargets = true
Verbose = true
)");
    CHECK_EQ(c.width, 1920);
    CHECK_EQ(c.height, 1080);
    CHECK(!c.borderless);
    CHECK(!c.nativeResolution);
    CHECK_EQ(c.anisotropy, 8);
    CHECK_EQ(c.shadowResolution, 2048);
    CHECK(c.antiAliasing == AntiAliasing::Off);
    CHECK_EQ(c.frameRate, 144);
    CHECK(!c.skipIntro);
    CHECK(!c.autoLoadOnStart);
    CHECK(!c.skipPlaceholders);
    CHECK(!c.logMovies);
    CHECK(!c.enableAltF4);
    CHECK(!c.enableWinKey);
    CHECK_EQ(c.menuKey, VK_INSERT);
    CHECK(!c.showWelcome);
    CHECK(c.logRenderTargets);
    CHECK(c.verbose);
}

// Missing keys and sections keep their defaults.
TEST(MissingKeysKeepDefaults) {
    Config c = Read("[Graphics]\nFrameRate = 120\n");
    const Config d;
    CHECK_EQ(c.frameRate, 120);
    CHECK_EQ(c.anisotropy, d.anisotropy);
    CHECK_EQ(c.borderless, d.borderless);
    CHECK_EQ(c.menuKey, d.menuKey);
}

// Case, spacing, inline comments, CRLF.
TEST(ParserIsForgiving) {
    Config c = Read("  [graphics]  \r\n  framerate=240 ; comment\r\n; FrameRate = 90\r\n# also a comment\r\n"
                    "[OVERLAY]\r\nMENUKEY = f10\r\n[display]\r\nborderless = No\r\n");
    CHECK_EQ(c.frameRate, 240);
    CHECK_EQ(c.menuKey, VK_F10);
    CHECK(!c.borderless);
}

TEST(BoolSpellings) {
    for (const char* yes : { "true", "1", "yes", "on", "TRUE" })
        CHECK(Read(std::string("[Debug]\nVerbose = ") + yes + "\n").verbose);
    for (const char* no : { "false", "0", "no", "off", "maybe" })
        CHECK(!Read(std::string("[Debug]\nVerbose = ") + no + "\n").verbose);
}

// Out-of-range or unknown values fall back to safe values.
TEST(BadValuesFallBack) {
    CHECK_EQ(Read("[Graphics]\nFrameRate = 29\n").frameRate, 60);
    CHECK_EQ(Read("[Graphics]\nFrameRate = 30\n").frameRate, 30);
    CHECK_EQ(Read("[Graphics]\nFrameRate = 45\n").frameRate, 60);
    CHECK_EQ(Read("[Graphics]\nFrameRate = 59\n").frameRate, 60);
    CHECK_EQ(Read("[Graphics]\nFrameRate = 1001\n").frameRate, 60);
    CHECK_EQ(Read("[Graphics]\nFrameRate = 0\n").frameRate, 0);
    CHECK_EQ(Read("[Graphics]\nFrameRate = 1000\n").frameRate, 1000);
    CHECK_EQ(Read("[Graphics]\nFrameRate = fast\n").frameRate, Config{}.frameRate); // unreadable: the default
    CHECK_EQ(Read("[Graphics]\nShadowResolution = 3000\n").shadowResolution, 4096);
    CHECK_EQ(Read("[Graphics]\nShadowResolution = 8192\n").shadowResolution, 8192);
    CHECK_EQ(Read("[Graphics]\nAnisotropy = 99\n").anisotropy, 16);
    CHECK_EQ(Read("[Graphics]\nAnisotropy = -4\n").anisotropy, 0);
    CHECK(Read("[Graphics]\nAntiAliasing = MSAA\n").antiAliasing == AntiAliasing::SMAA);
    CHECK(Read("[Graphics]\nAntiAliasing = SMAA+FXAA\n").antiAliasing == AntiAliasing::SMAA_FXAA);
    CHECK(Read("[Graphics]\nAntiAliasing = smaa+fxaa\n").antiAliasing == AntiAliasing::SMAA_FXAA);
    CHECK(Read("[Graphics]\nAntiAliasing = FXAA\n").antiAliasing == AntiAliasing::SMAA);
    CHECK(Read("[Graphics]\nAntiAliasing = none\n").antiAliasing == AntiAliasing::Off);
    CHECK_EQ(Read("[Overlay]\nMenuKey = Banana\n").menuKey, VK_F8);
}

// ---- ini writing ------------------------------------------------------------

// The shipped ini: the built-in defaults, byte for byte.
TEST(FirstRunWritesDistIni) {
    auto p = Scratch() / "first_run.ini";
    std::filesystem::remove(p);
    LoadConfig(p.wstring());
    std::string written = ReadFile(p), dist = ReadFile(OPPW3FIX_DIST_INI);
    auto norm = [](std::string s) {
        std::string o;
        for (char ch : s) if (ch != '\r') o += ch;
        while (!o.empty() && o.back() == '\n') o.pop_back();
        return o;
    };
    CHECK(!written.empty());
    CHECK(norm(written) == norm(dist));
}

TEST(SaveReplacesInPlace) {
    auto p = TempIni("save.ini", "; top comment\r\n[Graphics]\r\n; how fast\r\nFrameRate = 60 ; inline\r\nAnisotropy = 16\r\n");
    CHECK(SaveConfigValue(p.wstring(), "Graphics", "FrameRate", "144"));
    CHECK_EQ(ReadFile(p), std::string("; top comment\r\n[Graphics]\r\n; how fast\r\nFrameRate = 144\r\nAnisotropy = 16\r\n"));
}

TEST(SaveKeepsLineEndingsAndKeyCase) {
    auto p = TempIni("save_lf.ini", "[graphics]\nframerate=60\n");
    CHECK(SaveConfigValue(p.wstring(), "Graphics", "FrameRate", "0"));
    CHECK_EQ(ReadFile(p), std::string("[graphics]\nframerate = 0\n"));
}

TEST(SaveAddsMissingKeyToItsSection) {
    auto p = TempIni("save_add.ini", "[Graphics]\nAnisotropy = 16\n\n[Debug]\nVerbose = false\n");
    CHECK(SaveConfigValue(p.wstring(), "Graphics", "FrameRate", "120"));
    CHECK_EQ(ReadFile(p), std::string("[Graphics]\nAnisotropy = 16\nFrameRate = 120\n\n[Debug]\nVerbose = false\n"));
}

TEST(SaveAddsMissingSection) {
    auto p = TempIni("save_sec.ini", "[Debug]\nVerbose = false");
    CHECK(SaveConfigValue(p.wstring(), "Overlay", "MenuKey", "F8"));
    CHECK_EQ(ReadFile(p), std::string("[Debug]\nVerbose = false\n\n[Overlay]\nMenuKey = F8\n"));
}

// A key with the same name in another section is not touched.
TEST(SaveOnlyTouchesItsSection) {
    auto p = TempIni("save_other.ini", "[A]\nX = 1\n[B]\nX = 2\n");
    CHECK(SaveConfigValue(p.wstring(), "B", "X", "3"));
    CHECK_EQ(ReadFile(p), std::string("[A]\nX = 1\n[B]\nX = 3\n"));
}

// What the menu writes, the reader reads back.
TEST(SaveThenRead) {
    auto p = TempIni("roundtrip.ini", ReadFile(OPPW3FIX_DIST_INI));
    CHECK(SaveConfigValue(p.wstring(), "Graphics", "FrameRate", "240"));
    CHECK(SaveConfigValue(p.wstring(), "Overlay", "MenuKey", KeyName(VK_HOME)));
    Config c;
    ReadConfig(p.wstring(), c);
    CHECK_EQ(c.frameRate, 240);
    CHECK_EQ(c.menuKey, VK_HOME);
    CHECK(!std::filesystem::exists(p.wstring() + L".tmp"));
}

// ---- key names --------------------------------------------------------------

TEST(KeyNamesRoundTrip) {
    CHECK(KeyCount() > 0);
    for (int i = 0; i < KeyCount(); ++i) CHECK_EQ(KeyFromName(KeyName(KeyAt(i))), KeyAt(i));
    CHECK_EQ(KeyFromName("pageup"), VK_PRIOR);
    CHECK_EQ(KeyFromName("F13"), 0);
    CHECK_EQ(std::string(KeyName(0x41)), std::string("?"));
}

// ---- pattern scanning (on this program's own .rdata) ------------------------

extern const uint8_t kPatA[] = { 0x5A, 0xC3, 0x11, 0x7E, 0x99, 0x42, 0x07, 0xE1 };
extern const uint8_t kPatB[] = { 0x5A, 0xC3, 0x22, 0x7E, 0x99, 0x42, 0x07, 0xE1 };
extern const uint8_t kPatC[] = { 0x00, 0xD7, 0x3B, 0x91, 0x6C, 0xF0, 0x2E, 0x85 };

TEST(MatchAtParsesPatterns) {
    CHECK(MatchAt(kPatA, "5A C3 11 7E"));
    CHECK(MatchAt(kPatA, "5a c3 ?? 7e"));
    CHECK(MatchAt(kPatA, "5AC3"));
    CHECK(!MatchAt(kPatA, "5A C3 12"));
    CHECK(!MatchAt(kPatA, "5G"));
    CHECK(!MatchAt(kPatA, "5A C"));
    CHECK(!MatchAt(kPatA, ""));
    CHECK(!MatchAt(nullptr, "5A"));
}

TEST(FindUniqueText) {
    CHECK(FindUnique(".rdata", "5A C3 11 7E 99 42 07 E1") == kPatA);
    CHECK(FindUnique(".rdata", "5A C3 22 7E 99 42 07 E1") == kPatB);
    CHECK(FindUnique(".rdata", "5A C3 ?? 7E 99 42 07 E1") == nullptr); // two matches: ambiguous
    CHECK(FindUnique(".rdata", "D7 3B 91 6C F0 2E 85 13 37 13 37") == nullptr); // none
    CHECK(FindUnique(".nosuch", "5A C3 11 7E") == nullptr);
    CHECK(FindUnique(".rdata", "zz") == nullptr);
}

TEST(FindAllText) {
    auto all = FindAll(".rdata", "5A C3 ?? 7E 99 42 07 E1");
    CHECK_EQ(all.size(), size_t(2));
    CHECK(all.size() == 2 && ((all[0] == kPatA && all[1] == kPatB) || (all[0] == kPatB && all[1] == kPatA)));
    CHECK(all.size() == 2 && all[0] < all[1]);
    CHECK(FindAll(".rdata", "D7 3B 91 6C F0 2E 85 13 37 13 37").empty());
    CHECK(FindAll(".rdata", "zz").empty());
}

TEST(FindUniqueBytes) {
    CHECK(FindUnique(".rdata", kPatC, sizeof(kPatC)) == kPatC);
    // With an alignment the scan only looks at aligned offsets.
    const bool aligned4 = (reinterpret_cast<uintptr_t>(kPatC) & 3) == 0;
    CHECK((FindUnique(".rdata", kPatC + 1, 7, 4) != nullptr) == ((reinterpret_cast<uintptr_t>(kPatC + 1) & 3) == 0));
    CHECK((FindUnique(".rdata", kPatC, sizeof(kPatC), 4) != nullptr) == aligned4);
}

TEST(WriteBytesToReadOnlyData) {
    static const uint8_t ro[4] = { 1, 2, 3, 4 };
    const uint8_t now[4] = { 9, 9, 9, 9 };
    CHECK(WriteBytes(const_cast<uint8_t*>(ro), now, 4));
    auto v = reinterpret_cast<const volatile uint8_t*>(ro); // not folded to the constant
    CHECK(v[0] == 9 && v[3] == 9);
}

int main() {
    spdlog::set_level(spdlog::level::off); // the tested code warns on bad values: expected here
    for (auto& [name, fn] : Tests()) {
        g_test = name;
        int before = g_failures;
        fn();
        std::printf("%s %s\n", g_failures == before ? "ok  " : "FAIL", name);
    }
    std::error_code ec;
    std::filesystem::remove_all(Scratch(), ec);
    std::printf("\n%d tests, %d checks, %d failed\n", (int)Tests().size(), g_checks, g_failures);
    return g_failures ? 1 : 0;
}
