/*
 * PS4-style launcher for the port (Windows).
 *
 * A home screen in the spirit of the PS4's: the installed games as tiles in a row, the
 * focused one larger with its name and a Start button, its own background (PIC1) filling the
 * screen behind it; a function row above (install a package, settings, power) and a settings
 * screen as a list. Everything is drawn here with Direct2D/DirectWrite and the Segoe MDL2
 * Assets icon font; the only artwork shown is the player's own game's (sce_sys/icon0.png,
 * pic1.png). No console or Sony asset is used.
 *
 * Packages (.pkg) are unpacked by scripts/launcher_backend.py, which sorts them by their
 * param.sfo CATEGORY: the game, its update (<TITLE_ID>-UPDATE, laid over the game by run.py)
 * or additional content. The game starts through run.py with the settings stored in its
 * config file (cgps4.ini keys), which this menu edits.
 *
 * Keyboard: arrows, Enter/Space (OK), Esc/Backspace (back), F11 (full screen).
 * Controller (XInput): D-pad or left stick, A = OK, B = back, Start = start the game.
 */
#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <wincodec.h>
#include <xinput.h>
#include <winhttp.h>
#include <bcrypt.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "strings.h"

// ------------------------------------------------------------------ files and settings

static std::wstring g_port;        // the port folder (run.py, scripts/)
static std::wstring g_launcher_ini;
static std::wstring g_games_dir, g_data_dir, g_config;

static bool file_exists(const std::wstring& p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool dir_exists(const std::wstring& p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static std::wstring parent_dir(const std::wstring& p)
{
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(0, i);
}
static std::wstring widen(const std::string& s)
{
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
static std::string narrow(const std::wstring& w)
{
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static std::string read_file(const std::wstring& p)
{
    std::string s;
    FILE* f = _wfopen(p.c_str(), L"rb");
    if (!f) return s;
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    fclose(f);
    return s;
}
static std::wstring launcher_get(const wchar_t* key, const std::wstring& def, const wchar_t* section = L"Paths")
{
    wchar_t buf[2048];
    GetPrivateProfileStringW(section, key, def.c_str(), buf, 2048, g_launcher_ini.c_str());
    return buf;
}

// The port: the folder with run.py, the launcher's own or one above it (out/, launcher_ps4/).
static void find_port()
{
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring d = parent_dir(exe);
    g_launcher_ini = d + L"\\launcher_ps4.ini";
    for (int i = 0; i < 4; ++i) {
        if (file_exists(d + L"\\run.py")) { g_port = d; break; }
        d = parent_dir(d);
    }
    if (g_port.empty()) g_port = parent_dir(exe);
    g_games_dir = launcher_get(L"Games", g_port + L"\\games");
    g_data_dir = launcher_get(L"Data", g_port);
    g_config = launcher_get(L"Config", g_data_dir + L"\\cgps4.ini");
}

// The language of the menus and of the game: language= in the game's config (a code from kLangs).
// Before 0.1.1 it was the menus' only, [UI] Language= in launcher_ps4.ini: that choice is carried
// over, except pt, which was Brazilian. English until chosen.
static const wchar_t* g_locale = L"en-us";
static bool g_lang_chosen = false;


// Windows' own language among the menus' ones: where the first start's list begins.
static int windows_language()
{
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = L"";
    LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0);
    std::wstring w = name;
    for (auto& c : w) c = towlower(c);
    if (w == L"zh-hk" || w == L"zh-mo") w = L"zh-tw";
    for (int i = 0; i < LANG_COUNT; ++i)
        if (w == kLangs[i].locale) return i;
    std::wstring base = w.substr(0, w.find(L'-'));
    if (base == L"es") return find_language(L"es-419");
    for (int i = 0; i < LANG_COUNT; ++i)
        if (base == std::wstring(kLangs[i].locale).substr(0, base.size()) && base.size() > 1) return i;
    return find_language(L"en-US");
}

// The game's settings file: key=value lines (run.py and the runtime read it). Edits keep the
// other lines and comments as they are.
static std::map<std::wstring, std::wstring> g_cfg;

static std::wstring trim(const std::wstring& s)
{
    size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}
static void load_config()
{
    g_cfg.clear();
    std::wstring text = widen(read_file(g_config));
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || line[0] == L'#' || line[0] == L';') continue;
        size_t eq = line.find(L'=');
        if (eq != std::wstring::npos) g_cfg[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
}
static std::wstring cfg(const std::wstring& key, const std::wstring& def)
{
    auto it = g_cfg.find(key);
    return it == g_cfg.end() || it->second.empty() ? def : it->second;
}
static void cfg_set(const std::wstring& key, const std::wstring& value)
{
    std::string text = read_file(g_config), out;
    std::string k = narrow(key), v = narrow(value);
    bool done = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        std::string bare = line;
        bare.erase(0, bare.find_first_not_of(" \t"));
        if (!done && bare.compare(0, k.size(), k) == 0) {
            size_t after = bare.find_first_not_of(" \t", k.size());
            if (after != std::string::npos && bare[after] == '=') {
                out += k + "=" + v + "\n";
                done = true;
                continue;
            }
        }
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out += line + "\n";
    }
    if (!done) out += k + "=" + v + "\n";
    CreateDirectoryW(parent_dir(g_config).c_str(), nullptr);
    if (FILE* f = _wfopen(g_config.c_str(), L"wb")) {
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
    }
    g_cfg[key] = value;
}

static void load_language()
{
    int lang = find_language(cfg(L"language", L""));
    if (lang < 0) {
        std::wstring old = launcher_get(L"Language", L"", L"UI");
        lang = find_language(old == L"pt" ? L"pt-BR" : old);
        if (lang >= 0) cfg_set(L"language", kLangs[lang].code);
    }
    if (lang >= 0) { g_lang = lang; g_lang_chosen = true; }
    g_locale = kLangs[g_lang].locale;
}

// ------------------------------------------------------------------ games

// param.sfo: the game's title, id, version.
static std::map<std::string, std::string> read_sfo(const std::wstring& p)
{
    std::map<std::string, std::string> r;
    std::string d = read_file(p);
    if (d.size() < 20 || d.compare(0, 4, std::string("\0PSF", 4)) != 0) return r;
    auto u16 = [&](size_t o) { return (unsigned)(unsigned char)d[o] | (unsigned)(unsigned char)d[o + 1] << 8; };
    auto u32 = [&](size_t o) { return u16(o) | u16(o + 2) << 16; };
    unsigned keys = u32(8), data = u32(12), count = u32(16);
    for (unsigned i = 0; i < count && 20 + i * 16 + 16 <= d.size(); ++i) {
        size_t e = 20 + i * 16;
        unsigned key_off = u16(e), fmt = u16(e + 2), len = u32(e + 4), data_off = u32(e + 12);
        if (keys + key_off >= d.size() || data + data_off + len > d.size()) continue;
        std::string key(d.c_str() + keys + key_off);
        if (fmt == 0x0204 || fmt == 0x0004) {
            std::string v = d.substr(data + data_off, len);
            while (!v.empty() && v.back() == '\0') v.pop_back();
            r[key] = v;
        }
    }
    return r;
}

struct Addon { std::wstring dir, title, label; };
struct Game {
    std::wstring dir, title, id, version, update_version, update_dir;
    std::vector<Addon> addons;   // <dir>-DLC/<label>, from additional-content PKGs
    ID2D1Bitmap* icon = nullptr;
    ID2D1Bitmap* pic = nullptr;
    bool art_tried = false;
};
static std::vector<Game> g_games;

static void release_game_art()
{
    for (auto& g : g_games) {
        if (g.icon) g.icon->Release();
        if (g.pic) g.pic->Release();
        g.icon = g.pic = nullptr;
        g.art_tried = false;
    }
}

static void scan_games()
{
    release_game_art();
    g_games.clear();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_games_dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
        std::wstring dir = g_games_dir + L"\\" + fd.cFileName;
        if (!file_exists(dir + L"\\eboot.bin") || !file_exists(dir + L"\\sce_sys\\param.sfo")) continue;
        auto sfo = read_sfo(dir + L"\\sce_sys\\param.sfo");
        if (sfo["CATEGORY"] != "gd") continue;   // updates and add-ons are not tiles
        Game g;
        g.dir = dir;
        g.title = widen(sfo["TITLE"]);
        g.id = widen(sfo["TITLE_ID"]);
        g.version = widen(sfo["APP_VER"]);
        std::wstring upd = dir + L"-UPDATE";
        if (file_exists(upd + L"\\eboot.bin")) {
            g.update_dir = upd;
            g.update_version = widen(read_sfo(upd + L"\\sce_sys\\param.sfo")["APP_VER"]);
        }
        if (g.title.empty()) g.title = fd.cFileName;
        // Additional content: one folder per package under <game>-DLC.
        WIN32_FIND_DATAW ad;
        HANDLE ah = FindFirstFileW((dir + L"-DLC\\*").c_str(), &ad);
        if (ah != INVALID_HANDLE_VALUE) {
            do {
                if (!(ad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || ad.cFileName[0] == L'.') continue;
                Addon a;
                a.dir = dir + L"-DLC\\" + ad.cFileName;
                a.label = ad.cFileName;
                a.title = widen(read_sfo(a.dir + L"\\sce_sys\\param.sfo")["TITLE"]);
                if (a.title.empty()) a.title = a.label;
                g.addons.push_back(a);
            } while (FindNextFileW(ah, &ad));
            FindClose(ah);
        }
        g_games.push_back(g);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static std::wstring version_label(const std::wstring& v)   // "01.07" -> "1.07"
{
    return v.size() > 1 && v[0] == L'0' ? v.substr(1) : v;
}

// ------------------------------------------------------------------ system detection

static std::wstring g_gpu_name;
static bool g_nvidia = false, g_rtx = false;
static int g_mon_w = 1920, g_mon_h = 1080, g_mon_hz = 60;

static void detect_system()
{
    DEVMODEW dm = {};
    dm.dmSize = sizeof dm;
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm)) {
        g_mon_w = (int)dm.dmPelsWidth;
        g_mon_h = (int)dm.dmPelsHeight;
        g_mon_hz = dm.dmDisplayFrequency > 1 ? (int)dm.dmDisplayFrequency : 60;
    }
    IDXGIFactory1* f = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f))) return;
    IDXGIAdapter1* a = nullptr;
    for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d;
        if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            bool nv = d.VendorId == 0x10DE;
            // The first real adapter, or an NVIDIA one found later (laptops: integrated first).
            if (g_gpu_name.empty() || (nv && !g_nvidia)) {
                g_gpu_name = d.Description;
                g_nvidia = nv;
                g_rtx = nv && g_gpu_name.find(L"RTX") != std::wstring::npos;
            }
        }
        a->Release();
    }
    f->Release();
}

// NVIDIA DLSS: the port ships its bridge (gow3_dlss.dll) but not NVIDIA's DLSS library
// (nvngx_dlss.dll). On an RTX card the launcher downloads it from NVIDIA's own repository once the
// player accepts NVIDIA's license ("DLSS library" below); it goes beside the runtime.
static std::wstring runtime_dir()
{
    std::wstring bin = g_port + L"\\bin";
    return file_exists(bin + L"\\cgps4-runtime.exe") ? bin : g_port + L"\\out";
}
// DLSS could run here, but NVIDIA's library has not been downloaded yet.
static bool dlss_missing()
{
    std::wstring d = runtime_dir();
    return g_rtx && file_exists(d + L"\\gow3_dlss.dll") && !file_exists(d + L"\\nvngx_dlss.dll");
}

// The frame rate cg_fps=auto picks (run.py): the refresh over 1-4, the first in 30..60.
static int auto_fps()
{
    for (int n = 1; n <= 4; ++n)
        if (g_mon_hz % n == 0 && g_mon_hz / n >= 30 && g_mon_hz / n <= 60) return g_mon_hz / n;
    return std::min(60, g_mon_hz / 2);
}

// ------------------------------------------------------------------ settings model

struct Choice { std::wstring value, label; };
struct Setting {
    std::wstring key, label, def, help;
    std::vector<Choice> choices;
    std::function<std::wstring()> disabled;   // why it cannot change now, or ""
};
struct Section { wchar_t icon; std::wstring label, help; std::vector<Setting> items; };
static std::vector<Section> g_sections;

static void build_settings()
{
    g_sections.clear();
    std::wstring dlss_off = !g_rtx ? F(T(L"Requires an NVIDIA RTX graphics card (found: {0})."), g_gpu_name)
                          : dlss_missing() ? T(L"NVIDIA's DLSS library is not installed yet: select this to download it.")
                                           : L"";
    std::wstring fps_auto = F(T(L"Automatic ({0} FPS on this display)"), std::to_wstring(auto_fps()));
    std::wstring on = T(L"On"), off = T(L"Off");

    Section video{0xE7F4, T(L"Video"), T(L"Resolution, frame rate and DLSS"), {}};
    video.items.push_back({L"display_mode", T(L"Display mode"), L"windowed",
        T(L"Window, borderless full screen (quick switching between programs) or exclusive full screen."),
        {{L"windowed", T(L"Window")}, {L"borderless", T(L"Borderless full screen")}, {L"fullscreen", T(L"Full screen")}}, nullptr});
    std::wstring above = T(L" (above the display)");
    auto res = [&](const wchar_t* v, const wchar_t* l, int h) {
        return Choice{v, std::wstring(l) + (h > g_mon_h ? above : L"")};
    };
    // Ultrawide: the game shows more of the scene at the sides (src/runtime_camera.c).
    std::vector<Choice> sizes{res(L"720p", L"1280 x 720 (720p)", 720), res(L"1080p", L"1920 x 1080 (1080p)", 1080),
                              res(L"1440p", L"2560 x 1440 (1440p)", 1440), res(L"4k", L"3840 x 2160 (4K)", 2160)};
    auto wide = [&](int w, int h) {
        const std::wstring value = std::to_wstring(w) + L"x" + std::to_wstring(h);
        for (const Choice& c : sizes)
            if (c.value == value) return;
        sizes.push_back({value, std::to_wstring(w) + L" x " + std::to_wstring(h) + L" (ultrawide)" +
                                    (w > g_mon_w || h > g_mon_h ? above : L"")});
    };
    wide(2560, 1080);
    wide(3440, 1440);
    if (g_mon_w * 10 > g_mon_h * 18) wide(g_mon_w, g_mon_h); // this display's own
    video.items.push_back({L"cg_output", T(L"Resolution"), L"1080p",
        F(T(L"The size of the game's final image. Your display: {0}. Above it, the image is scaled down on screen, with more sharpness."),
          std::to_wstring(g_mon_w) + L"x" + std::to_wstring(g_mon_h)),
        sizes, nullptr});
    video.items.push_back({L"cg_fps", T(L"Maximum frame rate"), L"auto",
        F(T(L"The PS4 runs this game at 30 FPS. The game's engine reaches about 60. Display: {0} Hz."), std::to_wstring(g_mon_hz)),
        {{L"auto", fps_auto}, {L"30", T(L"30 FPS (as on the PS4)")}, {L"40", L"40 FPS"}, {L"50", L"50 FPS"},
         {L"60", L"60 FPS"}}, nullptr});
    video.items.push_back({L"ue4_dlss", L"NVIDIA DLSS", g_rtx ? L"1" : L"0",
        T(L"Renders the game below the resolution and rebuilds the image with AI: sharper and faster."),
        {{L"1", on}, {L"0", off}}, [dlss_off] { return dlss_off; }});
    video.items.push_back({L"cg_render_scale", T(L"DLSS quality"), L"67",
        T(L"How much of the resolution the game renders before DLSS. DLAA: full resolution, anti-aliasing only."),
        {{L"100", L"DLAA (100%)"}, {L"67", T(L"Quality (67%)")}, {L"58", T(L"Balanced (58%)")}, {L"50", T(L"Performance (50%)")}},
        [dlss_off] {
            if (!dlss_off.empty()) return dlss_off;
            return cfg(L"ue4_dlss", L"1") == L"0" ? T(L"Turn DLSS on to choose its quality.") : std::wstring();
        }});
    video.items.push_back({L"hdr", L"HDR", L"1",
        T(L"Brighter lights, same colors. Works when HDR is on in the Windows display settings."),
        {{L"1", on}, {L"0", off}}, nullptr});
    video.items.push_back({L"vsync", T(L"Vertical sync (VSync)"), L"1",
        T(L"Prevents tearing. With FreeSync/G-Sync displays it can stay on."),
        {{L"1", on}, {L"0", off}}, nullptr});
    video.items.push_back({L"show_fps", T(L"Show FPS"), L"0", T(L"A frame counter in the corner of the screen."),
        {{L"1", on}, {L"0", off}}, nullptr});
    g_sections.push_back(video);

    Section audio{0xE767, T(L"Sound"), T(L"Volume"), {}};
    audio.items.push_back({L"audio", T(L"Game sound"), L"on", T(L"Off: the game runs silently."),
        {{L"on", on}, {L"off", off}}, nullptr});
    std::vector<Choice> volumes;
    for (int v = 100; v >= 0; v -= 10) volumes.push_back({std::to_wstring(v), std::to_wstring(v) + L"%"});
    audio.items.push_back({L"audio_volume", T(L"Master volume"), L"100", T(L"The volume of all the game's sound."), volumes,
        [] { return cfg(L"audio", L"on") == L"off" ? T(L"The game's sound is off.") : std::wstring(); }});
    g_sections.push_back(audio);

    Section pad{0xE7FC, T(L"Controller"), T(L"Motion sensor"), {}};
    pad.items.push_back({L"pad_stick_gyro", T(L"Aim the painting with"), L"auto",
        T(L"The game paints with the DualShock 4's motion sensor. Controllers without one (Xbox) use the right stick."),
        {{L"auto", T(L"Automatic")}, {L"1", T(L"Right stick")}, {L"0", T(L"The controller's motion sensor")},
         {L"mouse", T(L"Mouse")}}, nullptr});
    std::vector<Choice> speeds;
    for (int v = 20; v <= 300; v += v < 200 ? 20 : 50) speeds.push_back({std::to_wstring(v), std::to_wstring(v) + L"%"});
    pad.items.push_back({L"mouse_sensitivity", T(L"Mouse sensitivity"), L"100",
        T(L"The mouse turns the camera and aims the painting. The left button is R2 (paints), the right one L2."), speeds,
        [] { return cfg(L"pad_stick_gyro", L"auto") != L"mouse" ? T(L"Choose Mouse above to use it.") : std::wstring(); }});
    pad.items.push_back({L"key_prompts", T(L"Button prompts"), L"0",
        T(L"What the game's hints and menus show. A change applies the next time the game starts."),
        {{L"0", T(L"Controller buttons")}, {L"1", T(L"Keyboard keys")}}, nullptr});
    g_sections.push_back(pad);

    Section game{0xE7B8, T(L"Game"), T(L"Version and update"), {}};
    game.items.push_back({L"game_update", T(L"Game version"), L"1",
        T(L"With the update installed, the game can start in the updated or the original version."),
        {{L"1", T(L"Updated")}, {L"0", T(L"Original (1.00)")}},
        [] {
            for (auto& g : g_games) if (!g.update_dir.empty()) return std::wstring();
            return T(L"No update installed (install the update PKG).");
        }});
    g_sections.push_back(game);

    // One language for the menus and the game.
    Section lang{0xE774, T(L"Language"), T(L"Launcher and game language"), {}};
    Setting ls{L"language", T(L"Launcher and game language"), L"en-US",
        T(L"Applies to these menus and to the game."), {}, nullptr};
    for (auto& l : kLangs) ls.choices.push_back({l.code, l.name});
    lang.items.push_back(ls);
    g_sections.push_back(lang);
}

static std::wstring setting_get(const Setting& s)
{
    return cfg(s.key, s.def);
}

static std::wstring setting_value_label(const Setting& s)
{
    std::wstring v = setting_get(s);
    for (auto& c : s.choices) if (c.value == v) return c.label;
    return v;
}

// ------------------------------------------------------------------ processes

// The Python that ships in the package (python\ beside run.py), else one installed in PATH.
static std::wstring find_python()
{
    std::wstring own = g_port + L"\\python\\python.exe";
    if (!g_port.empty() && file_exists(own)) return own;
    wchar_t buf[MAX_PATH];
    for (const wchar_t* exe : {L"python.exe", L"py.exe"}) {
        if (SearchPathW(nullptr, exe, nullptr, MAX_PATH, buf, nullptr)) {
            std::wstring p = buf;
            if (p.find(L"WindowsApps") == std::wstring::npos) return p;   // not the Store stub
        }
    }
    return L"";
}

static std::wstring quote(const std::wstring& s) { return L"\"" + s + L"\""; }

// Starts a hidden child with extra environment variables; its output goes to out (if given).
static HANDLE spawn(const std::wstring& cmd, const std::map<std::wstring, std::wstring>& extra, HANDLE out)
{
    std::map<std::wstring, std::wstring> env;
    wchar_t* block = GetEnvironmentStringsW();
    for (wchar_t* p = block; *p; p += wcslen(p) + 1) {
        std::wstring kv = p;
        size_t eq = kv.find(L'=', 1);
        if (eq != std::wstring::npos) env[kv.substr(0, eq)] = kv.substr(eq + 1);
    }
    FreeEnvironmentStringsW(block);
    for (auto& [k, v] : extra) env[k] = v;
    std::wstring flat;
    for (auto& [k, v] : env) flat += k + L"=" + v + L'\0';
    flat += L'\0';

    STARTUPINFOW si = {};
    si.cb = sizeof si;
    if (out) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = si.hStdError = out;
        si.hStdInput = nullptr;
    }
    PROCESS_INFORMATION pi = {};
    std::wstring line = cmd;
    if (!CreateProcessW(nullptr, &line[0], nullptr, nullptr, out != nullptr,
                        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, &flat[0], g_port.c_str(), &si, &pi))
        return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

// ------------------------------------------------------------------ UI state

enum class Mode { Home, Settings, Choice, Installing, Message, Addons, Update, Updating, Language, Confirm, About, Dlss };
static Mode g_mode = Mode::Home;
enum class Row { Functions, Games, Actions };
static Row g_row = Row::Games;
static int g_func = 1, g_game = 0, g_action = 0;
static int g_sec = 0, g_item = 0, g_settings_level = 0;   // level 0: sections, 1: their items
static int g_choice = 0;
static std::wstring g_msg_title, g_msg_text;
static Mode g_msg_back = Mode::Home;

static HWND g_hwnd = nullptr;

enum Key { K_LEFT, K_RIGHT, K_UP, K_DOWN, K_OK, K_BACK, K_START };
static void on_key(Key k);

// Mouse: each frame the drawing records what can be pointed at (design-space rectangles, the
// last drawn on top). Pointing calls hover (moves the focus there), clicking calls click.
struct Hit { float x, y, w, h; std::function<void()> hover, click; };
static std::vector<Hit> g_hits;
static int g_hover_func = -1;   // the function icon under the pointer (its label shows)
static void hit(float x, float y, float w, float h, std::function<void()> hover, std::function<void()> click)
{
    g_hits.push_back({x, y, w, h, std::move(hover), std::move(click)});
}
static const Hit* hit_at(float x, float y)
{
    for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it)
        if (x >= it->x && x < it->x + it->w && y >= it->y && y < it->y + it->h) return &*it;
    return nullptr;
}
// A modal layer: pointing and clicking stop at it (what is under it does not react).
static void hit_modal(std::function<void()> click = nullptr) { hit(-4000, -4000, 9000, 9000, nullptr, std::move(click)); }
static HANDLE g_game_proc = nullptr;
static std::wstring g_game_log;

struct Install {
    std::mutex m;
    std::wstring step, error, done, warn;
    unsigned long long cur = 0, total = 0;
    bool running = false, finished = false;
};
static Install g_inst;
static Mode g_install_from = Mode::Home;

// What the backend found in a PKG before installing it (launcher_backend.py check --menu): the
// player sees it and decides; a package the port cannot use is refused with the reason.
struct PkgCheck {
    std::mutex m;
    std::wstring pkg, kind, version, title, title_id, verdict;
    unsigned long long size = 0;
    bool installed = false, finished = false;
    std::vector<std::vector<std::wstring>> issues;   // code, args...
};
static PkgCheck g_chk;
static int g_confirm_btn = 0;   // 0 Install, 1 Cancel

static void message(const std::wstring& title, const std::wstring& text, Mode back)
{
    g_msg_title = title;
    g_msg_text = text;
    g_msg_back = back;
    g_mode = Mode::Message;
}

// ------------------------------------------------------------------ actions

static std::wstring pick_pkg()
{
    std::wstring result;
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return result;
    COMDLG_FILTERSPEC f[] = {{nullptr, L"*.pkg"}};
    std::wstring filter = T(L"PS4 package (*.pkg)");
    f[0].pszName = filter.c_str();
    d->SetFileTypes(1, f);
    d->SetTitle(T(L"Choose the package (game, update or additional content)").c_str());
    if (SUCCEEDED(d->Show(g_hwnd))) {
        IShellItem* it = nullptr;
        if (SUCCEEDED(d->GetResult(&it))) {
            PWSTR p = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { result = p; CoTaskMemFree(p); }
            it->Release();
        }
    }
    d->Release();
    return result;
}

// The backend's "@step kind|version|title" in the menu language.
static std::wstring step_text(const std::wstring& raw)
{
    size_t a = raw.find(L'|'), b = a == std::wstring::npos ? a : raw.find(L'|', a + 1);
    if (b == std::wstring::npos) return raw;
    std::wstring kind = raw.substr(0, a), ver = raw.substr(a + 1, b - a - 1), title = raw.substr(b + 1);
    if (kind == L"update") return F(T(L"Installing update {0}: {1}"), version_label(ver), title);
    if (kind == L"dlc") return F(T(L"Installing additional content: {0}"), title);
    return F(T(L"Installing the game: {0}"), title);
}

static std::wstring human_bytes(unsigned long long b);

static std::vector<std::wstring> split_bar(const std::wstring& s)
{
    std::vector<std::wstring> out;
    size_t pos = 0;
    for (;;) {
        size_t bar = s.find(L'|', pos);
        out.push_back(s.substr(pos, bar == std::wstring::npos ? std::wstring::npos : bar - pos));
        if (bar == std::wstring::npos) return out;
        pos = bar + 1;
    }
}

static std::wstring bytes_arg(const std::wstring& v) { return human_bytes(_wcstoui64(v.c_str(), nullptr, 10)); }

// A backend check or refusal ("code|arg|...", launcher_backend.py) in the menu language; anything
// else (an unexpected Python error) as it came.
static std::wstring issue_text(const std::vector<std::wstring>& i)
{
    auto a = [&](size_t n) { return n + 1 < i.size() ? i[n + 1] : std::wstring(); };
    const std::wstring& c = i.empty() ? L"" : i[0];
    if (c == L"not_pkg") return T(L"This file is not a PS4 package (PKG).");
    if (c == L"unreadable") return F(T(L"The file could not be read: {0}"), a(0));
    if (c == L"incomplete")
        return F(T(L"The file is incomplete: it has {0} of {1}. The download or the copy did not finish; get the file again."),
                 bytes_arg(a(0)), bytes_arg(a(1)));
    if (c == L"damaged")
        return T(L"The package could not be opened: the file is damaged, or it is a kind of PKG this launcher cannot read (for example, an encrypted one from the store).");
    if (c == L"unknown_kind") return F(T(L"\"{1}\" is not a game, an update or an add-on (package type {0})."), a(0), a(1));
    if (c == L"other_game")
        return F(T(L"This package is for another game: {0} ({1}). This launcher only installs Concrete Genie (CUSA11834 / CUSA11875)."), a(0), a(1));
    if (c == L"other_region")
        return F(T(L"This is Concrete Genie from another region ({0}). The port was made and tested with the American and European versions ({1}): it may not start or work correctly."), a(0), a(1));
    if (c == L"region_mismatch")
        return F(T(L"This package is for the {0} version of the game, and the installed one is {1}. Updates and add-ons must be from the same region as the game."), a(0), a(1));
    if (c == L"needs_game") return T(L"Install the game's PKG first: updates and add-ons are installed over the game.");
    if (c == L"untested_version")
        return F(a(0) == L"update"
                     ? T(L"This is update {0}; the port was made for update {1}. The game may not start, or start without the port's improvements (60 FPS, resolution, DLSS).")
                     : T(L"This is version {0} of the game; the port was made for version {1}. The game may not start, or start without the port's improvements (60 FPS, resolution, DLSS)."),
                 version_label(a(1)), version_label(a(2)));
    if (c == L"older_update")
        return F(T(L"This update ({0}) is older than the one installed ({1}) and will replace it."), version_label(a(0)), version_label(a(1)));
    if (c == L"same_update") return F(T(L"Update {0} is already installed (from another file); it will be installed again."), version_label(a(0)));
    if (c == L"replaces_game")
        return F(T(L"The game is already installed (version {0}, from another file); its files will be written again."), version_label(a(0)));
    if (c == L"no_space")
        return F(T(L"Not enough free space on {2}: the package needs about {0} and {1} is free."), bytes_arg(a(0)), bytes_arg(a(1)), a(2));
    if (c == L"unknown_build")
        return F(T(L"The installed files are version {0} but not the build the port was tested with: the port's game patches stay off (60 FPS, resolution) and the game may not work correctly."),
                 version_label(a(1)));
    std::wstring raw;
    for (size_t n = 0; n < i.size(); ++n) raw += (n ? L"|" : L"") + i[n];
    return raw;
}

// launcher_backend.py <args>: its output lines go to `line` (on a worker thread), `end` runs once
// it exits. False when Python or the script cannot be started (the player was told).
static bool run_backend(const std::wstring& args, std::function<void(const std::string&)> line, std::function<void()> end)
{
    std::wstring py = find_python();
    if (py.empty()) {
        message(T(L"Python not found"), T(L"Installing uses Python (python.exe in PATH)."), Mode::Home);
        return false;
    }
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    CreatePipe(&rd, &wr, &sa, 0);
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    std::wstring cmd = quote(py) + L" -u " + quote(g_port + L"\\scripts\\launcher_backend.py") + L" " + args;
    HANDLE proc = spawn(cmd, {{L"PYTHONIOENCODING", L"utf-8"}}, wr);
    CloseHandle(wr);
    if (!proc) {
        CloseHandle(rd);
        message(T(L"Could not install"), T(L"The installer did not start."), Mode::Home);
        return false;
    }
    std::thread([rd, proc, line, end] {
        std::string buf, l;
        char chunk[4096];
        DWORD n;
        while (ReadFile(rd, chunk, sizeof chunk, &n, nullptr) && n) {
            buf.append(chunk, n);
            size_t nl;
            while ((nl = buf.find('\n')) != std::string::npos) {
                l = buf.substr(0, nl);
                if (!l.empty() && l.back() == '\r') l.pop_back();
                line(l);
                buf.erase(0, nl + 1);
            }
        }
        if (!buf.empty()) line(buf);
        WaitForSingleObject(proc, INFINITE);
        CloseHandle(proc);
        CloseHandle(rd);
        end();
    }).detach();
    return true;
}

static void reset_install(const std::wstring& step)
{
    std::lock_guard<std::mutex> l(g_inst.m);
    g_inst.step = step;
    g_inst.error.clear();
    g_inst.done.clear();
    g_inst.warn.clear();
    g_inst.cur = g_inst.total = 0;
    g_inst.running = true;
    g_inst.finished = false;
}

// After the player confirmed: unpack it.
static void start_install(const std::wstring& pkg)
{
    CreateDirectoryW(g_games_dir.c_str(), nullptr);
    reset_install(T(L"Reading the package…"));
    auto line = [](const std::string& l) {
        std::lock_guard<std::mutex> g(g_inst.m);
        if (l.rfind("@step ", 0) == 0) g_inst.step = step_text(widen(l.substr(6)));
        else if (l.rfind("@progress ", 0) == 0) sscanf(l.c_str() + 10, "%llu %llu", &g_inst.cur, &g_inst.total);
        else if (l.rfind("@done ", 0) == 0) g_inst.done = widen(l.substr(6));
        else if (l.rfind("@warn ", 0) == 0) g_inst.warn += (g_inst.warn.empty() ? L"" : L"\n\n") + issue_text(split_bar(widen(l.substr(6))));
        else if (l.rfind("@error ", 0) == 0) g_inst.error = issue_text(split_bar(widen(l.substr(7))));
        else if (!l.empty() && g_inst.error.empty() && l.find("Error") != std::string::npos) g_inst.error = widen(l);
    };
    auto end = [] {
        std::lock_guard<std::mutex> g(g_inst.m);
        if (g_inst.done.empty() && g_inst.error.empty()) g_inst.error = T(L"The installer ended without finishing.");
        g_inst.running = false;
        g_inst.finished = true;
    };
    if (run_backend(L"install " + quote(pkg) + L" " + quote(g_games_dir), line, end)) g_mode = Mode::Installing;
}

// A PKG to install: the backend reads it first, then the player sees what it is (Mode::Confirm).
static void check_package(const std::wstring& pkg)
{
    {
        std::lock_guard<std::mutex> l(g_chk.m);
        g_chk.pkg = pkg;
        g_chk.kind.clear(); g_chk.version.clear(); g_chk.title.clear(); g_chk.title_id.clear();
        g_chk.verdict.clear();
        g_chk.issues.clear();
        g_chk.size = 0;
        g_chk.installed = g_chk.finished = false;
    }
    reset_install(T(L"Checking the package…"));
    auto line = [](const std::string& l) {
        std::lock_guard<std::mutex> g(g_chk.m);
        if (l.rfind("@info ", 0) == 0) {
            auto f = split_bar(widen(l.substr(6)));
            if (f.size() >= 6) {
                g_chk.kind = f[0]; g_chk.version = f[1];
                g_chk.size = _wcstoui64(f[2].c_str(), nullptr, 10);
                g_chk.installed = f[3] == L"1";
                g_chk.title_id = f[4];
                for (size_t n = 5; n < f.size(); ++n) g_chk.title += (n > 5 ? L"|" : L"") + f[n];
            }
        } else if (l.rfind("@issue ", 0) == 0) g_chk.issues.push_back(split_bar(widen(l.substr(7))));
        else if (l.rfind("@verdict ", 0) == 0) g_chk.verdict = widen(l.substr(9));
        else if (!l.empty() && g_chk.verdict.empty() && l.find("Error") != std::string::npos)
            g_chk.issues.push_back({widen(l)});
    };
    auto end = [] {
        std::lock_guard<std::mutex> g(g_chk.m);
        if (g_chk.verdict.empty()) {
            g_chk.verdict = L"refuse";
            if (g_chk.issues.empty()) g_chk.issues.push_back({T(L"The installer ended without finishing.")});
        }
        g_chk.finished = true;
    };
    Mode from = g_mode;
    if (run_backend(L"check " + quote(pkg) + L" " + quote(g_games_dir) + L" --menu", line, end)) {
        g_install_from = from;
        g_mode = Mode::Installing;
    }
}

static void install_package()
{
    std::wstring pkg = pick_pkg();
    if (!pkg.empty()) check_package(pkg);
}

static void start_game()
{
    if (g_games.empty()) { install_package(); return; }
    const Game& g = g_games[std::min(g_game, (int)g_games.size() - 1)];
    std::wstring py = find_python();
    if (py.empty()) {
        message(T(L"Python not found"), T(L"The game starts through run.py (python.exe in PATH)."), Mode::Home);
        return;
    }
    CreateDirectoryW(g_data_dir.c_str(), nullptr);
    g_game_log = g_data_dir + L"\\launcher-game.log";
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE log = CreateFileW(g_game_log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, nullptr);
    std::map<std::wstring, std::wstring> env = {
        {L"GOW3_GAME_DIR", g.dir}, {L"GOW3_DATA_DIR", g_data_dir}, {L"GOW3_CONFIG", g_config},
        {L"PYTHONUNBUFFERED", L"1"}, {L"PYTHONIOENCODING", L"utf-8"}};
    g_game_proc = spawn(quote(py) + L" " + quote(g_port + L"\\run.py"), env, log == INVALID_HANDLE_VALUE ? nullptr : log);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (!g_game_proc) {
        message(T(L"Could not start"), T(L"run.py did not start."), Mode::Home);
        return;
    }
    // As on the console: the menu steps aside while the game runs and comes back after.
    ShowWindow(g_hwnd, SW_HIDE);
    HANDLE proc = g_game_proc;
    DWORD start = GetTickCount();
    std::thread([proc, start] {
        WaitForSingleObject(proc, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(proc, &code);
        PostMessageW(g_hwnd, WM_APP + 1, code, GetTickCount() - start);
    }).detach();
}

static std::wstring log_tail(const std::wstring& p, size_t lines)
{
    std::wstring t = widen(read_file(p));
    size_t pos = t.size(), count = 0;
    while (pos > 0 && count <= lines) {
        pos = t.find_last_of(L'\n', pos - 1);
        if (pos == std::wstring::npos) { pos = 0; break; }
        ++count;
    }
    return trim(t.substr(pos));
}

// ------------------------------------------------------------------ port updates
//
// New builds of the port are GitHub releases of the repository in launcher_ps4.ini
// ([Updates] Repo=owner/name). At start the launcher reads the releases in the background; a
// newer one than this build shows a notification and a badge on Updates, whose screen lists
// what each newer release changes (its notes) with Update now / Later / Skip this version.
// Updating downloads the release's .zip, unpacks it over the port (the games, saves and
// settings are kept) and starts the new launcher.

static const wchar_t kVersion[] = L"0.1.4rc";

struct Release { std::wstring tag, name, notes, zip; };
struct Updates {
    std::mutex m;
    bool checking = false, checked = false;
    std::wstring error;
    std::vector<Release> newer;           // newest first
    std::wstring step;                    // while updating
    unsigned long long cur = 0, total = 0;
    bool applying = false, applied = false;
};
static Updates g_upd;
static ULONGLONG g_toast_at = 0;
static std::wstring g_toast_tag;   // the newer release announced
static float g_news_scroll = 0;
static int g_update_btn = 0;

// The port's releases: github.com/mpolizel/CGPS4Recomp, unless launcher_ps4.ini names another
// repository ([Updates] Repo=owner/name; Repo=none turns the check off).
static const wchar_t kDefaultRepo[] = L"mpolizel/CGPS4Recomp";
// Started by RecompLauncher (RECOMPLAUNCHER=1): it keeps the port up to date itself, so this
// launcher neither looks for nor installs updates (its rule; a direct start still checks).
static bool by_recomplauncher()
{
    wchar_t v[8];
    DWORD n = GetEnvironmentVariableW(L"RECOMPLAUNCHER", v, 8);
    return n == 1 && v[0] == L'1';
}

static std::wstring update_repo()
{
    std::wstring r = trim(launcher_get(L"Repo", L"", L"Updates"));
    if (r.empty()) return kDefaultRepo;
    return r == L"none" ? L"" : r;
}

// "v1.2.3" / "1.2" -> comparable number (digits 0-9 per part, as the port numbers versions).
static long long version_value(const std::wstring& v)
{
    long long r = 0;
    int parts = 0;
    size_t i = 0;
    while (i < v.size() && !iswdigit(v[i])) ++i;
    while (i < v.size() && parts < 4) {
        long long n = 0;
        while (i < v.size() && iswdigit(v[i])) n = n * 10 + (v[i++] - L'0');
        r = r * 1000 + n;
        ++parts;
        if (i < v.size() && v[i] == L'.') ++i; else break;
    }
    while (parts++ < 4) r *= 1000;
    // A release candidate ("0.0.1rc") comes before the release of the same number ("0.0.1").
    bool candidate = i < v.size() && (v[i] == L'r' || v[i] == L'R' || v[i] == L'-');
    return r * 2 + (candidate ? 0 : 1);
}

static std::string http_get(const std::wstring& host, const std::wstring& path, std::wstring& err)
{
    std::string body;
    HINTERNET s = WinHttpOpen(L"PS4PortLauncher/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    HINTERNET c = s ? WinHttpConnect(s, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    if (r) WinHttpSetOption(r, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect);
    if (r && WinHttpSendRequest(r, L"Accept: application/vnd.github+json\r\n", (DWORD)-1, nullptr, 0, 0, 0) &&
        WinHttpReceiveResponse(r, nullptr)) {
        DWORD status = 0, sz = sizeof status;
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
        DWORD n;
        char buf[16384];
        while (WinHttpReadData(r, buf, sizeof buf, &n) && n) body.append(buf, n);
        if (status != 200) { err = L"HTTP " + std::to_wstring(status); body.clear(); }
    } else {
        err = F(T(L"no connection ({0})"), std::to_wstring(GetLastError()));
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return body;
}

// The JSON string after "key": from `from` on (GitHub's release list), unescaped.
static std::string json_str(const std::string& j, const std::string& key, size_t from, size_t* at = nullptr)
{
    size_t k = j.find("\"" + key + "\"", from);
    if (k == std::string::npos) return "";
    size_t q = j.find_first_not_of(" \t\r\n:", k + key.size() + 2);
    if (q == std::string::npos || j[q] != '"') { if (at) *at = k; return ""; }
    std::string out;
    for (size_t i = q + 1; i < j.size(); ++i) {
        char ch = j[i];
        if (ch == '"') { if (at) *at = i; return out; }
        if (ch != '\\' || i + 1 >= j.size()) { out += ch; continue; }
        char e = j[++i];
        if (e == 'n') out += '\n';
        else if (e == 't') out += '\t';
        else if (e == 'r') {}
        else if (e == 'u' && i + 4 < j.size()) {
            unsigned cp = (unsigned)strtoul(j.substr(i + 1, 4).c_str(), nullptr, 16);
            i += 4;
            if (cp < 0x80) out += (char)cp;
            else if (cp < 0x800) { out += (char)(0xC0 | cp >> 6); out += (char)(0x80 | (cp & 0x3F)); }
            else { out += (char)(0xE0 | cp >> 12); out += (char)(0x80 | (cp >> 6 & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
        } else out += e;
    }
    return out;
}

static void notify(const std::wstring& tag)
{
    g_toast_tag = tag;
    g_toast_at = GetTickCount64();
}

static void start_update_check(bool announce)
{
    std::wstring repo = update_repo();
    if (repo.empty() || by_recomplauncher()) return;
    {
        std::lock_guard<std::mutex> l(g_upd.m);
        if (g_upd.checking) return;
        g_upd.checking = true;
    }
    std::thread([repo, announce] {
        std::wstring err;
        std::string j = http_get(L"api.github.com", L"/repos/" + repo + L"/releases?per_page=15", err);
        std::vector<Release> newer;
        size_t pos = 0;
        long long mine = version_value(kVersion);
        // Each release object: its tag, name, notes and first .zip asset.
        while ((pos = j.find("\"tag_name\"", pos)) != std::string::npos) {
            size_t next = j.find("\"tag_name\"", pos + 10);
            std::string obj_end = j.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
            Release r;
            r.tag = widen(json_str(j, "tag_name", pos));
            r.name = widen(json_str(obj_end, "name", 0));
            r.notes = widen(json_str(obj_end, "body", 0));
            size_t a = obj_end.find("\"browser_download_url\"");
            while (a != std::string::npos) {
                std::string url = json_str(obj_end, "browser_download_url", a);
                if (url.size() > 4 && url.compare(url.size() - 4, 4, ".zip") == 0) { r.zip = widen(url); break; }
                a = obj_end.find("\"browser_download_url\"", a + 20);
            }
            bool draft = obj_end.find("\"draft\": true") != std::string::npos || obj_end.find("\"draft\":true") != std::string::npos;
            if (!draft && version_value(r.tag) > mine) newer.push_back(r);
            pos += 10;
        }
        std::sort(newer.begin(), newer.end(), [](const Release& x, const Release& y) {
            return version_value(x.tag) > version_value(y.tag);
        });
        std::lock_guard<std::mutex> l(g_upd.m);
        g_upd.checking = false;
        g_upd.checked = true;
        g_upd.error = err;
        g_upd.newer = newer;
        std::wstring skipped = launcher_get(L"Skipped", L"", L"Updates");
        if (announce && !newer.empty() && newer[0].tag != skipped)
            notify(newer[0].tag);
    }).detach();
}

static bool update_pending()
{
    std::lock_guard<std::mutex> l(g_upd.m);
    return !g_upd.newer.empty();
}

static void skip_update()
{
    std::lock_guard<std::mutex> l(g_upd.m);
    if (!g_upd.newer.empty())
        WritePrivateProfileStringW(L"Updates", L"Skipped", g_upd.newer[0].tag.c_str(), g_launcher_ini.c_str());
}

static bool run_wait(const std::wstring& cmd)
{
    HANDLE p = spawn(cmd, {}, nullptr);
    if (!p) return false;
    WaitForSingleObject(p, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(p, &code);
    CloseHandle(p);
    return code == 0;
}

// Downloads the newest release's zip, unpacks it beside the port and copies it over the port
// (robocopy, keeping games/, user/ and the launcher's own settings), then restarts.
static void apply_update()
{
    Release r;
    {
        std::lock_guard<std::mutex> l(g_upd.m);
        if (g_upd.newer.empty() || g_upd.applying || by_recomplauncher()) return;
        r = g_upd.newer[0];
        g_upd.applying = true;
        g_upd.applied = false;
        g_upd.error.clear();
        g_upd.step = F(T(L"Downloading version {0}…"), r.tag);
        g_upd.cur = g_upd.total = 0;
    }
    g_mode = Mode::Updating;
    std::thread([r] {
        auto fail = [](const std::wstring& why) {
            std::lock_guard<std::mutex> l(g_upd.m);
            g_upd.error = why;
            g_upd.applying = false;
        };
        if (r.zip.empty()) return fail(T(L"This version has no .zip package to install."));
        URL_COMPONENTS uc = {sizeof uc};
        wchar_t host[256], path[2048];
        uc.lpszHostName = host; uc.dwHostNameLength = 256;
        uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
        if (!WinHttpCrackUrl(r.zip.c_str(), 0, 0, &uc)) return fail(T(L"Invalid download address."));
        std::wstring stage = g_port + L"\\update-stage", zip = stage + L".zip";
        HINTERNET s = WinHttpOpen(L"PS4PortLauncher/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
        HINTERNET c = s ? WinHttpConnect(s, host, INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
        HINTERNET q = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
        DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        if (q) WinHttpSetOption(q, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect);
        bool ok = q && WinHttpSendRequest(q, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(q, nullptr);
        FILE* f = ok ? _wfopen(zip.c_str(), L"wb") : nullptr;
        if (f) {
            wchar_t len[32];
            DWORD sz = sizeof len;
            if (WinHttpQueryHeaders(q, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, len, &sz, nullptr)) {
                std::lock_guard<std::mutex> l(g_upd.m);
                g_upd.total = _wtoi64(len);
            }
            char buf[65536];
            DWORD n;
            while (WinHttpReadData(q, buf, sizeof buf, &n) && n) {
                fwrite(buf, 1, n, f);
                std::lock_guard<std::mutex> l(g_upd.m);
                g_upd.cur += n;
            }
            fclose(f);
        }
        if (q) WinHttpCloseHandle(q);
        if (c) WinHttpCloseHandle(c);
        if (s) WinHttpCloseHandle(s);
        if (!f) return fail(T(L"The download could not be completed."));
        {
            std::lock_guard<std::mutex> l(g_upd.m);
            g_upd.step = F(T(L"Installing version {0}…"), r.tag);
        }
        run_wait(L"cmd /c rmdir /s /q " + quote(stage));
        CreateDirectoryW(stage.c_str(), nullptr);
        if (!run_wait(L"tar -xf " + quote(zip) + L" -C " + quote(stage))) return fail(T(L"The downloaded package could not be opened."));
        // A zip with one top folder: its contents are the port.
        std::wstring from = stage;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((stage + L"\\*").c_str(), &fd);
        int entries = 0;
        std::wstring only;
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.cFileName[0] == L'.') continue;
                ++entries;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) only = fd.cFileName;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        if (entries == 1 && !only.empty()) from = stage + L"\\" + only;
        // The running launcher cannot be overwritten: it is renamed first (Windows allows it).
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        std::wstring old = std::wstring(exe) + L".old";
        DeleteFileW(old.c_str());
        MoveFileW(exe, old.c_str());
        // robocopy: exit codes below 8 are success.
        HANDLE p = spawn(L"robocopy " + quote(from) + L" " + quote(g_port) +
                         L" /E /NFL /NDL /NJH /NJS /XD games user update-stage /XF launcher_ps4.ini", {}, nullptr);
        DWORD code = 16;
        if (p) { WaitForSingleObject(p, INFINITE); GetExitCodeProcess(p, &code); CloseHandle(p); }
        if (code >= 8) { MoveFileW(old.c_str(), exe); return fail(T(L"The new files could not be copied.")); }
        if (!file_exists(exe)) MoveFileW(old.c_str(), exe);
        run_wait(L"cmd /c rmdir /s /q " + quote(stage));
        DeleteFileW(zip.c_str());
        std::lock_guard<std::mutex> l(g_upd.m);
        g_upd.applying = false;
        g_upd.applied = true;
    }).detach();
}

// ------------------------------------------------------------------ DLSS library
//
// nvngx_dlss.dll 310.9.16 from NVIDIA's repository (the version the bridge was built and tested
// with), checked by its SHA-256 before it is used.
static const wchar_t kDlssUrl[] = L"https://raw.githubusercontent.com/NVIDIA/DLSS/v310.9.16/lib/Windows_x86_64/rel/nvngx_dlss.dll";
static const char kDlssSha256[] = "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e";
static const unsigned long long kDlssBytes = 58956912;
static const wchar_t kDlssLicense[] = L"https://github.com/NVIDIA/DLSS/blob/v310.9.16/LICENSE.txt";

struct DlssDownload {
    std::mutex m;
    bool running = false, done = false;
    std::wstring error;
    unsigned long long cur = 0;
};
static DlssDownload g_dlss;
static Mode g_dlss_back = Mode::Home;
static int g_dlss_btn = 0;

static void open_dlss(Mode back)
{
    g_dlss_back = back;
    g_dlss_btn = 0;
    {
        std::lock_guard<std::mutex> l(g_dlss.m);
        if (!g_dlss.running) { g_dlss.done = false; g_dlss.error.clear(); }
    }
    g_mode = Mode::Dlss;
}

// Once per install: the offer at start on an RTX card without NVIDIA's library.
static void offer_dlss()
{
    if (g_mode == Mode::Home && dlss_missing() && launcher_get(L"Offered", L"", L"DLSS") != L"1") open_dlss(Mode::Home);
}

static void dlss_answered() { WritePrivateProfileStringW(L"DLSS", L"Offered", L"1", g_launcher_ini.c_str()); }

static void download_dlss()
{
    {
        std::lock_guard<std::mutex> l(g_dlss.m);
        if (g_dlss.running) return;
        g_dlss.running = true;
        g_dlss.done = false;
        g_dlss.error.clear();
        g_dlss.cur = 0;
    }
    dlss_answered();
    std::thread([] {
        auto finish = [](const std::wstring& err) {
            std::lock_guard<std::mutex> l(g_dlss.m);
            g_dlss.error = err;
            g_dlss.done = err.empty();
            g_dlss.running = false;
        };
        std::wstring dir = runtime_dir(), part = dir + L"\\nvngx_dlss.dll.part", dst = dir + L"\\nvngx_dlss.dll";
        URL_COMPONENTS uc = {sizeof uc};
        wchar_t host[256], path[2048];
        uc.lpszHostName = host; uc.dwHostNameLength = 256;
        uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
        if (!WinHttpCrackUrl(kDlssUrl, 0, 0, &uc)) return finish(T(L"Invalid download address."));
        HINTERNET s = WinHttpOpen(L"PS4PortLauncher/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
        HINTERNET c = s ? WinHttpConnect(s, host, INTERNET_DEFAULT_HTTPS_PORT, 0) : nullptr;
        HINTERNET q = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
        DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        if (q) WinHttpSetOption(q, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof redirect);
        bool ok = q && WinHttpSendRequest(q, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(q, nullptr);
        DWORD status = 0, sz = sizeof status;
        if (ok) WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
        std::wstring err;
        if (!ok) err = F(T(L"no connection ({0})"), std::to_wstring(GetLastError()));
        else if (status != 200) err = L"HTTP " + std::to_wstring(status);
        // The file is hashed as it arrives.
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        unsigned char digest[32] = {};
        FILE* f = nullptr;
        if (err.empty()) {
            BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
            if (alg) BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0);
            f = _wfopen(part.c_str(), L"wb");
            if (!f || !hash) err = T(L"The file could not be saved.");
        }
        if (err.empty()) {
            char buf[65536];
            DWORD n;
            unsigned long long got = 0;
            while (WinHttpReadData(q, buf, sizeof buf, &n) && n) {
                if (fwrite(buf, 1, n, f) != n) { err = T(L"The file could not be saved."); break; }
                BCryptHashData(hash, (PUCHAR)buf, n, 0);
                got += n;
                std::lock_guard<std::mutex> l(g_dlss.m);
                g_dlss.cur = got;
            }
            if (err.empty() && got != kDlssBytes) err = T(L"The download could not be completed.");
            if (err.empty()) BCryptFinishHash(hash, digest, sizeof digest, 0);
        }
        if (f) fclose(f);
        if (hash) BCryptDestroyHash(hash);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        if (q) WinHttpCloseHandle(q);
        if (c) WinHttpCloseHandle(c);
        if (s) WinHttpCloseHandle(s);
        if (err.empty()) {
            char hex[65];
            for (int i = 0; i < 32; ++i) sprintf(hex + i * 2, "%02x", digest[i]);
            if (strcmp(hex, kDlssSha256) != 0) err = T(L"The downloaded file is not the expected DLSS library (its checksum does not match).");
        }
        if (err.empty() && !MoveFileExW(part.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) err = T(L"The file could not be saved.");
        if (!err.empty()) DeleteFileW(part.c_str());
        finish(err);
    }).detach();
}

static void open_updates()
{
    g_mode = Mode::Update;
    g_news_scroll = 0;
    g_update_btn = 0;
    if (!g_upd.checked) start_update_check(false);
}

// ------------------------------------------------------------------ add-ons

static int g_addon = 0;
static void open_addons()
{
    g_mode = Mode::Addons;
    g_addon = 0;
}

// ------------------------------------------------------------------ rendering

static ID2D1Factory* g_d2d = nullptr;
static IDWriteFactory* g_dw = nullptr;
static IWICImagingFactory* g_wic = nullptr;
static ID2D1HwndRenderTarget* g_rt = nullptr;
static ID2D1SolidColorBrush* g_brush = nullptr;
static ID2D1LinearGradientBrush *g_bg = nullptr, *g_shade = nullptr, *g_shade_left = nullptr;
static IDWriteTextFormat *f_tiny, *f_small, *f_body, *f_item, *f_title, *f_big, *f_clock, *f_icon, *f_icon_big, *f_icon_small;
static float g_w = 1280, g_h = 720, g_scale = 1, g_ox = 0, g_oy = 0;
static float g_game_pos = 0, g_pic_a = 0, g_func_a = 0, g_sec_pos = 0, g_item_pos = 0;
static int g_pic_for = -1;
static ULONGLONG g_t0 = GetTickCount64(), g_last = 0;

static IDWriteTextFormat* fmt(const wchar_t* family, float size, DWRITE_FONT_WEIGHT w = DWRITE_FONT_WEIGHT_NORMAL)
{
    IDWriteTextFormat* f = nullptr;
    g_dw->CreateTextFormat(family, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, g_locale, &f);
    f->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    return f;
}

static void create_formats()
{
    f_tiny = fmt(L"Segoe UI", 13);
    f_small = fmt(L"Segoe UI", 15);
    f_body = fmt(L"Segoe UI", 18);
    f_item = fmt(L"Segoe UI Semilight", 22);
    f_title = fmt(L"Segoe UI Light", 34);
    f_big = fmt(L"Segoe UI Light", 44);
    f_clock = fmt(L"Segoe UI Light", 24);
    f_icon = fmt(L"Segoe MDL2 Assets", 30);
    f_icon_big = fmt(L"Segoe MDL2 Assets", 64);
    f_icon_small = fmt(L"Segoe MDL2 Assets", 20);
    for (auto* f : {f_icon, f_icon_big, f_icon_small}) {
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    f_clock->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
}

static void set_language(int lang, bool save)
{
    g_lang = lang;
    g_locale = kLangs[lang].locale;
    if (save) {
        cfg_set(L"language", kLangs[lang].code);
        g_lang_chosen = true;
    }
    // The text formats carry the locale (line breaking, CJK forms): made again.
    for (auto** f : {&f_tiny, &f_small, &f_body, &f_item, &f_title, &f_big, &f_clock, &f_icon, &f_icon_big, &f_icon_small})
        if (*f) { (*f)->Release(); *f = nullptr; }
    create_formats();
    build_settings();
}

static ID2D1LinearGradientBrush* gradient(D2D1_POINT_2F a, D2D1_POINT_2F b, std::initializer_list<D2D1_GRADIENT_STOP> stops)
{
    std::vector<D2D1_GRADIENT_STOP> s(stops);
    ID2D1GradientStopCollection* sc = nullptr;
    ID2D1LinearGradientBrush* br = nullptr;
    g_rt->CreateGradientStopCollection(s.data(), (UINT32)s.size(), &sc);
    g_rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(a, b), sc, &br);
    sc->Release();
    return br;
}

static void create_target()
{
    if (g_rt) return;
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    g_d2d->CreateHwndRenderTarget(D2D1::RenderTargetProperties(),
        D2D1::HwndRenderTargetProperties(g_hwnd, D2D1::SizeU(rc.right, rc.bottom)), &g_rt);
    g_rt->SetDpi(96, 96);
    g_rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1), &g_brush);
    // The PS4's default home: deep blue, lighter at the top.
    g_bg = gradient({0, 0}, {0, 720}, {{0.0f, D2D1::ColorF(0.07f, 0.24f, 0.52f)}, {0.55f, D2D1::ColorF(0.02f, 0.11f, 0.30f)},
                                       {1.0f, D2D1::ColorF(0.01f, 0.05f, 0.15f)}});
    g_shade = gradient({0, 0}, {0, 720}, {{0.0f, D2D1::ColorF(0, 0, 0, 0.55f)}, {0.30f, D2D1::ColorF(0, 0, 0, 0.10f)},
                                          {0.62f, D2D1::ColorF(0, 0, 0, 0.35f)}, {1.0f, D2D1::ColorF(0, 0, 0, 0.85f)}});
    g_shade_left = gradient({0, 0}, {1280, 0}, {{0.0f, D2D1::ColorF(0, 0, 0, 0.45f)}, {0.6f, D2D1::ColorF(0, 0, 0, 0.0f)}});
}

static void release_target()
{
    release_game_art();
    for (auto** b : {&g_bg, &g_shade, &g_shade_left}) if (*b) { (*b)->Release(); *b = nullptr; }
    if (g_brush) { g_brush->Release(); g_brush = nullptr; }
    if (g_rt) { g_rt->Release(); g_rt = nullptr; }
}

static ID2D1Bitmap* load_bitmap(const std::wstring& p)
{
    if (!file_exists(p)) return nullptr;
    ID2D1Bitmap* bmp = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    if (SUCCEEDED(g_wic->CreateDecoderFromFilename(p.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(g_wic->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeCustom)))
        g_rt->CreateBitmapFromWicBitmap(conv, nullptr, &bmp);
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    return bmp;
}

static void game_art(Game& g)
{
    if (g.art_tried || !g_rt) return;
    g.art_tried = true;
    g.icon = load_bitmap(g.dir + L"\\sce_sys\\icon0.png");
    g.pic = load_bitmap(g.dir + L"\\sce_sys\\pic1.png");
    if (!g.pic) g.pic = load_bitmap(g.dir + L"\\sce_sys\\pic0.png");
}

static void color(float r, float g, float b, float a = 1) { g_brush->SetColor(D2D1::ColorF(r, g, b, a)); }
static void white(float a) { color(1, 1, 1, a); }

static void text(const std::wstring& s, IDWriteTextFormat* f, float x, float y, float w, float h)
{
    g_rt->DrawTextW(s.c_str(), (UINT32)s.size(), f, D2D1::RectF(x, y, x + w, y + h), g_brush);
}
static void glyph(wchar_t g, IDWriteTextFormat* f, float x, float y, float w, float h)
{
    text(std::wstring(1, g), f, x, y, w, h);
}
static void fill(float x, float y, float w, float h, float r = 0)
{
    if (r > 0) g_rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), g_brush);
    else g_rt->FillRectangle(D2D1::RectF(x, y, x + w, y + h), g_brush);
}
static void frame(float x, float y, float w, float h, float t, float r = 0)
{
    if (r > 0) g_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), r, r), g_brush, t);
    else g_rt->DrawRectangle(D2D1::RectF(x, y, x + w, y + h), g_brush, t);
}
static void ease(float& v, float target, float dt, float speed = 12)
{
    v += (target - v) * std::min(1.0f, dt * speed);
    if (std::fabs(target - v) < 0.001f) v = target;
}

// Soft drifting light over the blue, as the PS4's default theme moves.
static void draw_ambient(float t, float a)
{
    if (a <= 0) return;
    g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_bg);
    for (int i = 0; i < 4; ++i) {
        float y = 380 + 60 * i + 30 * std::sin(t * 0.15f + i);
        D2D1_ELLIPSE e = D2D1::Ellipse(D2D1::Point2F(640 + 300 * std::sin(t * 0.07f + i * 1.7f), y), 900, 70 + 15 * i);
        color(0.45f, 0.70f, 1.0f, 0.035f * a);
        g_rt->FillEllipse(e, g_brush);
    }
    for (int i = 0; i < 46; ++i) {
        float seed = i * 12.9898f;
        float fx = std::fmod(std::fabs(std::sin(seed) * 43758.5f), 1.0f);
        float fy = std::fmod(std::fabs(std::sin(seed * 1.7f) * 24634.6f), 1.0f);
        float x = std::fmod(fx * 1400 + t * (6 + 10 * fy), 1400.0f) - 60;
        float y = 120 + fy * 560 + 18 * std::sin(t * 0.4f + i);
        float r = 1.2f + 2.6f * fy;
        color(0.75f, 0.88f, 1.0f, (0.10f + 0.20f * fx) * a);
        g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), r, r), g_brush);
    }
}

static void draw_bitmap_cover(ID2D1Bitmap* b, float a)
{
    if (!b || a <= 0) return;
    D2D1_SIZE_F s = b->GetSize();
    // Covers the whole window (the design space is letterboxed inside it).
    float vw = g_w / g_scale, vh = g_h / g_scale, vx = -g_ox / g_scale, vy = -g_oy / g_scale;
    float k = std::max(vw / s.width, vh / s.height);
    float w = s.width * k, h = s.height * k;
    g_rt->DrawBitmap(b, D2D1::RectF(vx + (vw - w) / 2, vy + (vh - h) / 2, vx + (vw + w) / 2, vy + (vh + h) / 2), a);
}

static std::wstring user_name()
{
    wchar_t buf[256];
    DWORD n = 256;
    return GetUserNameW(buf, &n) ? std::wstring(buf) : T(L"Player");
}

static void draw_header()
{
    // The player, top left: an initial in a circle and the Windows user's name.
    static std::wstring name = user_name();
    color(0.30f, 0.55f, 0.95f, 1);
    g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(78, 50), 20, 20), g_brush);
    white(1);
    IDWriteTextFormat* f = f_body;
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    text(name.substr(0, 1), f, 58, 38, 40, 26);
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    white(0.95f);
    text(name, f_body, 108, 38, 400, 26);
    // The clock, top right.
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t clock[16];
    swprintf(clock, 16, L"%02d:%02d", st.wHour, st.wMinute);
    white(0.95f);
    text(clock, f_clock, 1000, 30, 220, 36);
}

static const struct { wchar_t icon; const wchar_t* label; } kFunctions[] = {
    {0xE896, L"Install package (PKG)"}, {0xE895, L"Updates"}, {0xE713, L"Settings"}, {0xE946, L"About"},
    {0xE7E8, L"Exit"}};
static const int kFunctionCount = 5;

static void draw_functions(float t)
{
    // In the top band, between the player and the clock: bright and labelled when focused.
    bool focus = g_row == Row::Functions;
    float size = 44, gap = 18, total = kFunctionCount * size + (kFunctionCount - 1) * gap;
    float x0 = 640 - total / 2, y = 28;
    for (int i = 0; i < kFunctionCount; ++i) {
        float x = x0 + i * (size + gap);
        bool sel = focus && g_func == i, hov = g_hover_func == i;
        hit(x - 6, y - 6, size + 12, size + 12, [i] { g_hover_func = i; }, [i] {
            g_row = Row::Functions;
            g_func = i;
            on_key(K_OK);
            if (g_mode != Mode::Home) g_row = Row::Games;
        });
        if (sel) {
            white(0.92f);
            fill(x - 4, y - 4, size + 8, size + 8, 6);
            color(0.04f, 0.10f, 0.25f, 1);
        } else if (hov) {
            white(0.22f);
            fill(x - 4, y - 4, size + 8, size + 8, 6);
            white(1);
        } else {
            white(focus ? 0.85f : 0.45f);
        }
        glyph(kFunctions[i].icon, f_icon_small, x, y, size, size);
        if (i == 1 && update_pending()) {   // a newer port build: a dot on Updates
            color(0.35f, 0.70f, 1.0f, 1);
            g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + size - 4, y + 4), 5, 5), g_brush);
        }
        if (sel || hov) {
            f_small->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            white(1);
            text(T(kFunctions[i].label), f_small, x - 100, y + size + 10, size + 200, 22);
            f_small->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
    }
}

static void draw_tile_add(float x, float y, float s, bool sel)
{
    color(0.10f, 0.25f, 0.55f, sel ? 0.85f : 0.55f);
    fill(x, y, s, s, 3);
    white(sel ? 1 : 0.8f);
    glyph(0xE710, s > 180 ? f_icon_big : f_icon, x, y, s, s * 0.8f);
    f_small->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    text(T(L"Install package"), f_small, x, y + s * 0.68f, s, 24);
    f_small->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
}

static void draw_home(float t, float dt)
{
    int count = (int)g_games.size() + 1;   // + "install a package"
    g_game = std::min(g_game, count - 1);
    bool on_game = g_game < (int)g_games.size() && g_row != Row::Functions;
    ease(g_game_pos, (float)g_game, dt);
    ease(g_func_a, g_row == Row::Functions ? 1.0f : 0.0f, dt);

    // Background: the focused game's own art fades in over the blue.
    if (on_game) g_pic_for = g_game;
    ease(g_pic_a, on_game ? 1.0f : 0.0f, dt, 5);
    draw_ambient(t, 1);
    if (g_pic_for >= 0 && g_pic_for < (int)g_games.size()) {
        Game& g = g_games[g_pic_for];
        game_art(g);
        draw_bitmap_cover(g.pic, g_pic_a);
        if (g_pic_a > 0) {
            g_shade->SetOpacity(g_pic_a);
            g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_shade);
            g_shade_left->SetOpacity(g_pic_a);
            g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_shade_left);
        }
    }
    draw_header();
    draw_functions(t);

    // The tiles: the focused one large at the left, the others smaller after it, as on the PS4.
    // Each tile's size follows the eased focus; the row slides so the focus stays at x0.
    const float big = 230, small_ = 140, gap = 14, row_y = 170, x0 = 70;
    std::vector<float> xs(count), sizes(count);
    float acc = 0;
    for (int i = 0; i < count; ++i) {
        sizes[i] = small_ + (big - small_) * std::max(0.0f, 1.0f - std::fabs(i - g_game_pos));
        xs[i] = acc;
        acc += sizes[i] + gap;
    }
    int lo = std::max(0, std::min(count - 1, (int)std::floor(g_game_pos)));
    int hi = std::min(count - 1, lo + 1);
    float frac = g_game_pos - lo;
    float shift = x0 - (xs[lo] + (xs[hi] - xs[lo]) * frac);
    for (int i = 0; i < count; ++i) {
        float x = xs[i] + shift, s = sizes[i], y = row_y;
        if (x > 1300 || x + s < -260) continue;
        bool sel = i == g_game && g_row != Row::Functions;
        hit(x, y, s, s, nullptr, [i] {
            bool again = g_row != Row::Functions && g_game == i;
            g_row = Row::Games;
            g_game = i;
            if (again) on_key(K_OK);
        });
        float fade = (g_row == Row::Functions ? 0.6f : 1.0f) * (i < g_game_pos - 0.5f ? 0.45f : 1.0f);
        if (i < (int)g_games.size()) {
            Game& g = g_games[i];
            game_art(g);
            if (g.icon) g_rt->DrawBitmap(g.icon, D2D1::RectF(x, y, x + s, y + s), fade);
            else { color(0.2f, 0.3f, 0.5f, fade); fill(x, y, s, s, 3); }
        } else {
            draw_tile_add(x, y, s, sel);
        }
        if (sel) {
            white(0.95f);
            frame(x - 4, y - 4, s + 8, s + 8, 3, 4);
        }
    }

    // Under the row: the focused item's name, its Start button and what it runs with.
    float info_x = x0, info_y = row_y + big + 22;
    if (g_row != Row::Functions) {
        if (g_game < (int)g_games.size()) {
            Game& g = g_games[g_game];
            white(1);
            text(g.title, f_title, info_x, info_y, 900, 46);
            std::wstring v = F(T(L"Version {0}"), version_label(g.version));
            if (!g.update_dir.empty()) {
                bool upd = cfg(L"game_update", L"1") != L"0";
                v = F(T(L"Version {0}"), version_label(upd ? g.update_version : g.version)) + L"  ·  " +
                    (upd ? T(L"update installed") : T(L"original version (update off)"));
            }
            if (!g.addons.empty()) v += L"  ·  " + F(T(L"{0} add-on(s)"), std::to_wstring(g.addons.size()));
            white(0.8f);
            text(v, f_small, info_x, info_y + 50, 900, 22);
            std::wstring labels[3] = {T(L"Start"), T(L"Add-ons"), T(L"Settings")};
            const wchar_t icons[3] = {0xE768, 0xE7B8, 0xE713};
            float bx = info_x;
            for (int b = 0; b < 3; ++b) {
                float by = info_y + 86, bw = b == 0 ? 200 : 250, bh = 52;
                bool bsel = g_row == Row::Actions ? g_action == b : (g_row == Row::Games && b == 0);
                hit(bx, by, bw, bh, [b] { g_row = Row::Actions; g_action = b; }, [b] {
                    g_row = Row::Actions;
                    g_action = b;
                    on_key(K_OK);
                });
                white(bsel ? 0.95f : 0.14f);
                fill(bx, by, bw, bh, 4);
                if (bsel) color(0.05f, 0.10f, 0.25f, 1); else white(0.95f);
                glyph(icons[b], f_icon_small, bx + 8, by, 40, bh);
                f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                text(labels[b], f_body, bx + 52, by, bw - 56, bh);
                f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                bx += bw + 14;
            }
            std::wstring res = cfg(L"cg_output", L"1080p");
            if (res.find(L'x') == std::wstring::npos)
                for (auto& ch : res) ch = (wchar_t)towupper(ch);
            if (res == L"2160P") res = L"4K";
            if (res.size() > 1 && res.back() == L'P') res.back() = L'p';
            std::wstring summary = F(T(L"Resolution {0}   ·   {1} FPS   ·   DLSS {2}"), res,
                cfg(L"cg_fps", L"auto") == L"auto" ? std::to_wstring(auto_fps()) : cfg(L"cg_fps", L"auto"),
                g_rtx && !dlss_missing() && cfg(L"ue4_dlss", L"1") != L"0" ? T(L"on") : T(L"off"));
            white(0.7f);
            text(summary, f_small, info_x, info_y + 154, 900, 22);
        } else {
            white(1);
            text(T(L"Install package"), f_title, info_x, info_y, 900, 46);
            white(0.8f);
            text(T(L"Choose a .pkg file: the game, an update or additional content. The type is recognised from the package itself."), f_small, info_x, info_y + 50, 700, 60);
        }
    }

    // Button hints at the bottom.
    white(0.65f);
    std::wstring hints = g_row == Row::Functions ? T(L"Ⓐ / Enter  Open        ↓  Back to games")
                                                  : T(L"Ⓐ / Enter  Start        ↑  Function menu        Ⓑ / Esc  Back");
    text(hints, f_small, 70, 660, 1100, 24);
    if (g_games.empty()) {
        white(0.85f);
        text(T(L"No game installed yet: choose \"Install package\" and select the game's PKG."), f_body, 70, 570, 1100, 60);
    }
}

static void draw_panel(float x, float y, float w, float h)
{
    color(0.03f, 0.09f, 0.22f, 0.96f);
    fill(x, y, w, h, 6);
    white(0.18f);
    frame(x, y, w, h, 1, 6);
}

// The arrow left of a screen's title: back, for the mouse.
static void draw_back()
{
    static bool hov = false;
    bool h = hov;
    hov = false;
    hit(14, 94, 46, 46, [] { hov = true; }, [] { on_key(K_BACK); });
    if (h) { white(0.18f); fill(14, 94, 46, 46, 23); }
    white(h ? 1 : 0.7f);
    glyph(0xE72B, f_icon_small, 14, 94, 46, 46);
}

// About: who makes these ports, the credits, and a way to support them.
static const wchar_t kSupportUrl[] = L"https://buymeacoffee.com/mpolizel";

static void open_support() { ShellExecuteW(g_hwnd, L"open", kSupportUrl, nullptr, nullptr, SW_SHOWNORMAL); }

static void draw_about(float t)
{
    draw_ambient(t, 1);
    color(0, 0, 0, 0.25f);
    g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_brush);
    draw_header();
    white(1);
    glyph(0xE946, f_icon, 66, 92, 44, 50);
    text(T(L"About"), f_title, 120, 92, 800, 50);
    draw_back();
    white(0.6f);
    text(F(T(L"CGPS4Recomp, version {0}"), kVersion), f_small, 120, 142, 900, 22);
    float x = 120, y = 190, w = 1040, h = 370;
    draw_panel(x, y, w, h);
    std::wstring body =
        T(L"CGPS4Recomp is a fan-made PC port of Concrete Genie. The game's own PS4 code runs natively on your computer: a runtime written for these ports takes the place of the console's system, and shadPS4's video core draws the graphics.") +
        L"\n\n" +
        T(L"It is one of the recomp projects by mpolizel: console games brought to the PC with native code, from Super Nintendo classics to PlayStation 2, 3 and 4 games. They are made in free time, open source (GPL-2.0) and free of charge. No game files are included: you play with your own copy.") +
        L"\n\n" +
        T(L"Built on the work of bc160201983, BevelTipDrip and Porticus (the port this one started from), FelipePrado0 (gow3_pc) and the shadPS4 team.") +
        L"\n\n" +
        T(L"If you enjoy these ports and want to help the next ones happen, you can buy me a coffee. Thank you!");
    white(0.88f);
    text(body, f_body, x + 30, y + 25, w - 60, h - 50);
    // The support button (Enter / click opens the page in the browser).
    float bw = 300, bh = 52, bx = x, by = y + h + 22;
    static bool hov = false;
    bool hv = hov;
    hov = false;
    hit(bx, by, bw, bh, [] { hov = true; }, [] { open_support(); });
    color(1.0f, 0.87f, 0.0f, hv ? 1.0f : 0.92f);   // Buy Me a Coffee's yellow
    fill(bx, by, bw, bh, 6);
    color(0.1f, 0.08f, 0.05f, 1);
    glyph(0xEC32, f_icon_small, bx + 14, by, 40, bh);
    f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    text(T(L"Buy me a coffee"), f_body, bx + 60, by, bw - 70, bh);
    f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    white(0.7f);
    f_small->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    text(L"buymeacoffee.com/mpolizel", f_small, bx + bw + 20, by, 500, bh);
    f_small->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    white(0.65f);
    text(T(L"Ⓐ / Enter  Open the page        Ⓑ / Esc  Back"), f_small, 70, 674, 1100, 24);
}

static void draw_settings(float t, float dt)
{
    draw_ambient(t, 1);
    color(0, 0, 0, 0.25f);
    g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_brush);
    draw_header();
    white(1);
    draw_back();
    white(1);
    glyph(g_settings_level == 0 ? (wchar_t)0xE713 : g_sections[g_sec].icon, f_icon, 66, 92, 44, 50);
    std::wstring head = g_settings_level == 0 ? T(L"Settings") : g_sections[g_sec].label;
    text(head, f_title, 120, 92, 800, 50);

    // System summary, as the PS4's System Information.
    white(0.6f);
    std::wstring sys = F(T(L"Graphics card: {0}   ·   Display: {1} x {2}, {3} Hz"), g_gpu_name, std::to_wstring(g_mon_w),
                         std::to_wstring(g_mon_h), std::to_wstring(g_mon_hz));
    text(sys, f_small, 120, 142, 1100, 22);

    const float list_x = 120, list_y = 196, list_w = 1040;
    // A longer list gets lower rows: the help text under it starts at 590.
    const size_t rows = g_settings_level == 0 ? g_sections.size() : g_sections[g_sec].items.size();
    const float row_h = rows * 54.0f > 388.0f ? 388.0f / rows : 54.0f;
    if (g_settings_level == 0) {
        ease(g_sec_pos, (float)g_sec, dt);
        for (int i = 0; i < (int)g_sections.size(); ++i) {
            float y = list_y + i * row_h;
            bool sel = i == g_sec;
            hit(list_x, y, list_w, row_h - 6, [i] { g_sec = i; }, [i] { g_sec = i; on_key(K_OK); });
            if (sel) { white(0.95f); fill(list_x, y, list_w, row_h - 6, 3); color(0.04f, 0.10f, 0.25f, 1); }
            else { white(0.07f); fill(list_x, y, list_w, row_h - 6, 3); white(0.95f); }
            glyph(g_sections[i].icon, f_icon_small, list_x + 10, y, 50, row_h - 6);
            f_item->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            text(g_sections[i].label, f_item, list_x + 70, y, 400, row_h - 6);
            f_item->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            if (sel) color(0.04f, 0.10f, 0.25f, 0.7f); else white(0.55f);
            f_small->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            text(g_sections[i].help, f_small, list_x + 420, y, 600, row_h - 6);
            f_small->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    } else {
        auto& items = g_sections[g_sec].items;
        for (int i = 0; i < (int)items.size(); ++i) {
            const Setting& s = items[i];
            float y = list_y + i * row_h;
            bool sel = i == g_item;
            hit(list_x, y, list_w, row_h - 6, [i] { g_item = i; }, [i] { g_item = i; on_key(K_OK); });
            std::wstring why = s.disabled ? s.disabled() : L"";
            float a = why.empty() ? 1.0f : 0.45f;
            if (sel) { white(0.95f); fill(list_x, y, list_w, row_h - 6, 3); color(0.04f, 0.10f, 0.25f, a); }
            else { white(0.07f); fill(list_x, y, list_w, row_h - 6, 3); white(0.95f * a); }
            f_item->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            text(s.label, f_item, list_x + 24, y, 560, row_h - 6);
            f_item->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            text(why.empty() ? setting_value_label(s) : T(L"Unavailable"), f_item, list_x + 500, y, list_w - 524, row_h - 6);
            f_item->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            f_item->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
        if (g_item < (int)items.size()) {
            const Setting& s = items[g_item];
            std::wstring why = s.disabled ? s.disabled() : L"";
            white(0.75f);
            text(why.empty() ? s.help : why, f_body, list_x, 590, list_w, 60);
        }
    }
    white(0.65f);
    text(T(L"Ⓐ / Enter  Select        Ⓑ / Esc  Back"), f_small, 70, 660, 1100, 24);
}

// A list longer than the screen goes in columns, read downwards.
static int choice_rows(int n) { return n > 10 ? (n + 2) / 3 : n; }

// Moves in such a list: up and down through all of it, left and right between its columns.
static void move_choice(int& i, int n, Key k)
{
    int rows = choice_rows(n);
    if (k == K_UP) i = (i + n - 1) % n;
    else if (k == K_DOWN) i = (i + 1) % n;
    else if (k == K_LEFT && i >= rows) i -= rows;
    else if (k == K_RIGHT && i + rows < n) i += rows;
}

static void draw_choice()
{
    color(0, 0, 0, 0.55f);
    g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_brush);
    hit_modal([] { on_key(K_BACK); });   // a click outside closes it
    const Setting& s = g_sections[g_sec].items[g_item];
    int n = (int)s.choices.size(), rows = choice_rows(n), cols = (n + rows - 1) / rows;
    float row_h = 50, w = cols > 1 ? 1000.0f : 620.0f, h = 110 + row_h * rows, x = (1280 - w) / 2, y = (720 - h) / 2;
    float cell = (w - 40) / cols;
    draw_panel(x, y, w, h);
    white(1);
    text(s.label, f_item, x + 30, y + 22, w - 60, 34);
    std::wstring cur = setting_get(s);
    for (int i = 0; i < n; ++i) {
        float rx = x + 20 + i / rows * cell, ry = y + 72 + i % rows * row_h, rw = cell - (cols > 1 ? 6 : 0);
        bool sel = i == g_choice;
        hit(rx, ry, rw, row_h - 6, [i] { g_choice = i; }, [i] { g_choice = i; on_key(K_OK); });
        if (sel) { white(0.95f); fill(rx, ry, rw, row_h - 6, 3); }
        float c = sel ? 0.05f : 1.0f;
        color(c, sel ? 0.10f : 1.0f, sel ? 0.25f : 1.0f, 1);
        // The radio mark of the stored value.
        D2D1_ELLIPSE e = D2D1::Ellipse(D2D1::Point2F(rx + 26, ry + (row_h - 6) / 2), 9, 9);
        g_rt->DrawEllipse(e, g_brush, 2);
        if (s.choices[i].value == cur) g_rt->FillEllipse(D2D1::Ellipse(e.point, 5, 5), g_brush);
        f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        text(s.choices[i].label, f_body, rx + 50, ry, rw - 54, row_h - 6);
        f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
}

static std::wstring human_bytes(unsigned long long b)
{
    wchar_t buf[32];
    if (b >= (1ull << 30)) swprintf(buf, 32, L"%.1f GB", b / 1073741824.0);
    else if (b < (10ull << 20)) swprintf(buf, 32, L"%.1f MB", b / 1048576.0);
    else swprintf(buf, 32, L"%.0f MB", b / 1048576.0);
    return buf;
}

static void draw_installing(float t)
{
    draw_ambient(t, 1);
    draw_header();
    std::lock_guard<std::mutex> l(g_inst.m);
    float w = 760, h = 220, x = (1280 - w) / 2, y = 250;
    draw_panel(x, y, w, h);
    white(1);
    glyph(0xE896, f_icon, x + 28, y + 26, 44, 44);
    text(g_inst.step, f_item, x + 84, y + 30, w - 110, 40);
    float frac = g_inst.total ? (float)((double)g_inst.cur / g_inst.total) : 0;
    white(0.15f);
    fill(x + 40, y + 110, w - 80, 8, 4);
    color(0.35f, 0.65f, 1.0f, 1);
    if (g_inst.total) fill(x + 40, y + 110, (w - 80) * frac, 8, 4);
    else fill(x + 40 + (w - 160) * (0.5f + 0.5f * std::sin(t * 2.5f)), y + 110, 80, 8, 4);
    white(0.8f);
    std::wstring status = g_inst.total ? F(T(L"{0}%   ·   {1} of {2}"), std::to_wstring((int)(frac * 100)),
                                           human_bytes(g_inst.cur), human_bytes(g_inst.total))
                                       : T(L"Reading the package…");
    text(status, f_small, x + 40, y + 132, w - 80, 24);
    white(0.55f);
    text(T(L"This can take a few minutes. The package's own files are not changed."), f_small, x + 40, y + 168,
         w - 80, 40);
}

static void draw_message(float t)
{
    color(0, 0, 0, 0.55f);
    g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_brush);
    float w = 720, x = (1280 - w) / 2;
    IDWriteTextLayout* lay = nullptr;
    g_dw->CreateTextLayout(g_msg_text.c_str(), (UINT32)g_msg_text.size(), f_body, w - 60, 1000, &lay);
    DWRITE_TEXT_METRICS m = {};
    if (lay) lay->GetMetrics(&m);
    float h = 150 + std::min(380.0f, m.height), y = (720 - h) / 2;
    draw_panel(x, y, w, h);
    white(1);
    text(g_msg_title, f_item, x + 30, y + 22, w - 60, 34);
    white(0.85f);
    if (lay) {
        g_rt->PushAxisAlignedClip(D2D1::RectF(x + 30, y + 66, x + w - 30, y + h - 70), D2D1_ANTIALIAS_MODE_ALIASED);
        g_rt->DrawTextLayout(D2D1::Point2F(x + 30, y + 66), lay, g_brush);
        g_rt->PopAxisAlignedClip();
        lay->Release();
    }
    white(0.95f);
    fill(x + w - 150, y + h - 62, 120, 42, 4);
    hit_modal();
    hit(x + w - 150, y + h - 62, 120, 42, nullptr, [] { on_key(K_OK); });
    color(0.04f, 0.10f, 0.25f, 1);
    f_body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    text(T(L"OK"), f_body, x + w - 150, y + h - 62, 120, 42);
    f_body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
}

// What the chosen PKG is, what the player should know, and Install / Cancel (or only OK when the
// port cannot use it).
static void draw_confirm(float t)
{
    std::lock_guard<std::mutex> l(g_chk.m);
    bool refuse = g_chk.verdict == L"refuse", warn = g_chk.verdict == L"warn";
    color(0, 0, 0, 0.55f);
    g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_brush);
    std::wstring what;
    if (!g_chk.kind.empty()) {
        std::wstring kind = g_chk.kind == L"update" ? F(T(L"Update {0}"), version_label(g_chk.version))
                            : g_chk.kind == L"dlc"  ? T(L"Add-on")
                                                    : F(T(L"Game {0}"), version_label(g_chk.version));
        what = g_chk.title + L"\n" + kind + L"   ·   " + human_bytes(g_chk.size) + L"   ·   " + g_chk.title_id;
    }
    std::wstring body;
    for (auto& i : g_chk.issues) body += (body.empty() ? L"" : L"\n\n") + std::wstring(L"•  ") + issue_text(i);
    if (!refuse) {
        if (g_chk.installed) body += (body.empty() ? L"" : L"\n\n") + T(L"This package is already installed: installing it again only checks its files.");
        else if (!warn) body += (body.empty() ? L"" : L"\n\n") + T(L"The package is what this port expects.");
        if (warn) body += L"\n\n" + T(L"You can install it anyway, but the port was not made for it: problems that come from this package are not port bugs.");
    }
    float w = 820, x = (1280 - w) / 2;
    IDWriteTextLayout* lay = nullptr;
    g_dw->CreateTextLayout(body.c_str(), (UINT32)body.size(), f_body, w - 60, 1000, &lay);
    DWRITE_TEXT_METRICS m = {};
    if (lay) lay->GetMetrics(&m);
    float top = what.empty() ? 66 : 136;
    float h = top + 90 + std::min(330.0f, m.height), y = (720 - h) / 2;
    draw_panel(x, y, w, h);
    if (refuse) color(1.0f, 0.45f, 0.40f, 1); else if (warn) color(1.0f, 0.78f, 0.30f, 1); else white(1);
    glyph(refuse ? 0xE711 : warn ? 0xE7BA : 0xE896, f_icon_small, x + 24, y + 18, 40, 40);
    white(1);
    text(refuse ? T(L"This package cannot be installed") : warn ? T(L"Check before installing") : T(L"Install this package?"),
         f_item, x + 72, y + 22, w - 100, 34);
    if (!what.empty()) {
        white(0.07f);
        fill(x + 30, y + 66, w - 60, 56, 3);
        white(0.92f);
        text(what, f_small, x + 44, y + 72, w - 88, 48);
    }
    white(0.85f);
    if (lay) {
        g_rt->PushAxisAlignedClip(D2D1::RectF(x + 30, y + top, x + w - 30, y + h - 70), D2D1_ANTIALIAS_MODE_ALIASED);
        g_rt->DrawTextLayout(D2D1::Point2F(x + 30, y + top), lay, g_brush);
        g_rt->PopAxisAlignedClip();
        lay->Release();
    }
    hit_modal();
    std::vector<std::wstring> labels;
    if (refuse) labels = {T(L"OK")};
    else labels = {warn ? T(L"Install anyway") : T(L"Install"), T(L"Cancel")};
    float bx = x + w - 30;
    for (int b = (int)labels.size() - 1; b >= 0; --b) {
        float bw = b == 0 && labels.size() > 1 ? 230 : 150;
        bx -= bw;
        int id = refuse ? 1 : b;
        bool sel = refuse || g_confirm_btn == id;
        hit(bx, y + h - 62, bw, 42, [id] { g_confirm_btn = id; }, [id] { g_confirm_btn = id; on_key(K_OK); });
        white(sel ? 0.95f : 0.14f);
        fill(bx, y + h - 62, bw, 42, 4);
        if (sel) color(0.04f, 0.10f, 0.25f, 1); else white(0.95f);
        f_body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        text(labels[b], f_body, bx, y + h - 62, bw, 42);
        f_body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        bx -= 14;
    }
}

// The DLSS offer (NVIDIA's license, Accept and download / Read the license / Not now), its
// download and its result, over the screen it came from.
static void draw_dlss(float t)
{
    bool running, done;
    std::wstring error;
    unsigned long long cur;
    {
        std::lock_guard<std::mutex> l(g_dlss.m);
        running = g_dlss.running; done = g_dlss.done; error = g_dlss.error; cur = g_dlss.cur;
    }
    color(0, 0, 0, 0.55f);
    g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_brush);
    std::wstring title, body;
    std::vector<std::wstring> labels;
    if (running) title = T(L"Downloading NVIDIA DLSS…");
    else if (done) {
        title = T(L"NVIDIA DLSS is ready");
        body = T(L"DLSS is on: the game renders below the resolution and the image is rebuilt with AI. You can turn it off or change its quality in Settings > Video.");
        labels = {T(L"OK")};
    } else if (!error.empty()) {
        title = T(L"The download failed");
        body = error;
        labels = {T(L"Try again"), T(L"Close")};
    } else {
        title = T(L"NVIDIA DLSS for your graphics card");
        body = F(T(L"Your graphics card ({0}) can use NVIDIA DLSS: the game renders below the resolution and AI rebuilds the image, sharper and faster."), g_gpu_name) +
               L"\n\n" +
               F(T(L"NVIDIA's DLSS library is not part of the port. The launcher downloads it ({0}) from NVIDIA's own repository (github.com/NVIDIA/DLSS) and checks it. It is NVIDIA's software, under NVIDIA's license: by downloading it you accept that license."), human_bytes(kDlssBytes));
        labels = {T(L"Accept and download"), T(L"Read the license"), T(L"Not now")};
    }
    float w = 820, x = (1280 - w) / 2, h = running ? 190 : 330, y = (720 - h) / 2;
    draw_panel(x, y, w, h);
    if (!error.empty() && !running) color(1.0f, 0.45f, 0.40f, 1); else color(0.46f, 0.73f, 0.0f, 1);   // NVIDIA green
    glyph(!error.empty() && !running ? 0xE711 : done ? 0xE73E : 0xE7F4, f_icon_small, x + 24, y + 18, 40, 40);
    white(1);
    text(title, f_item, x + 72, y + 22, w - 100, 34);
    if (running) {
        float frac = (float)((double)cur / kDlssBytes);
        white(0.15f);
        fill(x + 40, y + 96, w - 80, 8, 4);
        color(0.46f, 0.73f, 0.0f, 1);
        fill(x + 40, y + 96, (w - 80) * frac, 8, 4);
        white(0.8f);
        text(std::to_wstring((int)(frac * 100)) + L"%   ·   " + human_bytes(cur) + L" / " + human_bytes(kDlssBytes),
             f_small, x + 40, y + 118, w - 80, 30);
        hit_modal();
        return;
    }
    white(0.85f);
    text(body, f_body, x + 30, y + 76, w - 60, h - 150);
    hit_modal();
    float bx = x + w - 30;
    for (int b = (int)labels.size() - 1; b >= 0; --b) {
        float bw = labels.size() == 3 ? (b == 0 ? 260 : b == 1 ? 210 : 150) : (b == 0 && labels.size() > 1 ? 200 : 150);
        bx -= bw;
        bool sel = g_dlss_btn == b;
        hit(bx, y + h - 62, bw, 42, [b] { g_dlss_btn = b; }, [b] { g_dlss_btn = b; on_key(K_OK); });
        white(sel ? 0.95f : 0.14f);
        fill(bx, y + h - 62, bw, 42, 4);
        if (sel) color(0.04f, 0.10f, 0.25f, 1); else white(0.95f);
        f_body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        text(labels[b], f_body, bx, y + h - 62, bw, 42);
        f_body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        bx -= 14;
    }
}

static void draw_addons(float t)
{
    draw_ambient(t, 1);
    color(0, 0, 0, 0.25f);
    g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_brush);
    draw_header();
    white(1);
    glyph(0xE7B8, f_icon, 66, 92, 44, 50);
    text(T(L"Add-ons"), f_title, 120, 92, 800, 50);
    draw_back();
    const Game* g = g_game < (int)g_games.size() ? &g_games[g_game] : nullptr;
    white(0.6f);
    text(g ? g->title : L"", f_small, 120, 142, 900, 22);
    const float list_x = 120, list_y = 190, row_h = 62, list_w = 1040;
    int n = g ? (int)g->addons.size() : 0;
    for (int i = 0; i <= n; ++i) {
        float y = list_y + i * row_h;
        bool sel = i == g_addon;
        hit(list_x, y, list_w, row_h - 6, [i] { g_addon = i; }, [i] { g_addon = i; on_key(K_OK); });
        if (sel) { white(0.95f); fill(list_x, y, list_w, row_h - 6, 3); color(0.04f, 0.10f, 0.25f, 1); }
        else { white(0.07f); fill(list_x, y, list_w, row_h - 6, 3); white(0.95f); }
        glyph(i < n ? 0xE73E : 0xE710, f_icon_small, list_x + 10, y, 50, row_h - 6);
        f_item->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        text(i < n ? g->addons[i].title : T(L"Install additional content (PKG)"), f_item, list_x + 70, y, 700, row_h - 6);
        if (i < n) {
            f_item->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            text(T(L"Installed"), f_item, list_x + 600, y, list_w - 624, row_h - 6);
            f_item->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        }
        f_item->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    white(0.75f);
    text(n ? T(L"Installed add-ons are available in the game.")
           : T(L"No additional content installed. Choose an add-on's PKG (for example, the Deluxe Edition's)."),
         f_body, list_x, 600, list_w, 50);
    white(0.65f);
    text(T(L"Ⓐ / Enter  Select        Ⓑ / Esc  Back"), f_small, 70, 660, 1100, 24);
}

// Release notes: GitHub's Markdown shown plainly (headings, bullets, paragraphs).
static std::wstring plain_notes(const std::wstring& md)
{
    std::wstring out;
    size_t pos = 0;
    while (pos <= md.size()) {
        size_t end = md.find(L'\n', pos);
        if (end == std::wstring::npos) end = md.size();
        std::wstring line = md.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && line.back() == L'\r') line.pop_back();
        size_t h = line.find_first_not_of(L'#');
        if (h > 0 && h != std::wstring::npos && line[h] == L' ') line = line.substr(h + 1);
        else if (line.rfind(L"- ", 0) == 0 || line.rfind(L"* ", 0) == 0) line = L"•  " + line.substr(2);
        // [text](link) -> text
        for (size_t o; (o = line.find(L"](")) != std::wstring::npos;) {
            size_t open = line.rfind(L'[', o), close = line.find(L')', o);
            if (open == std::wstring::npos || close == std::wstring::npos) break;
            line = line.substr(0, open) + line.substr(open + 1, o - open - 1) + line.substr(close + 1);
        }
        std::wstring clean;
        for (wchar_t c : line) if (c != L'*' && c != L'`') clean += c;
        out += clean + L"\n";
        if (end >= md.size()) break;
    }
    return trim(out);
}

static void draw_update(float t)
{
    draw_ambient(t, 1);
    color(0, 0, 0, 0.25f);
    g_rt->FillRectangle(D2D1::RectF(-400, -400, 1680, 1120), g_brush);
    draw_header();
    white(1);
    glyph(0xE895, f_icon, 66, 92, 44, 50);
    text(T(L"Port updates"), f_title, 120, 92, 800, 50);
    draw_back();
    white(0.6f);
    text(F(T(L"Installed version: {0}"), kVersion), f_small, 120, 142, 900, 22);

    std::vector<Release> newer;
    bool checking, checked;
    std::wstring error;
    {
        std::lock_guard<std::mutex> l(g_upd.m);
        newer = g_upd.newer;
        checking = g_upd.checking;
        checked = g_upd.checked;
        error = g_upd.error;
    }
    float x = 120, y = 190, w = 1040, h = 400;
    draw_panel(x, y, w, h);
    std::wstring body;
    if (by_recomplauncher())
        body = T(L"This port was started by RecompLauncher, which keeps it up to date: its updates are installed there.");
    else if (update_repo().empty())
        body = T(L"Automatic updates are not set up for this port yet.\n\nOnce the port has a GitHub repository, put it in launcher_ps4.ini:\n[Updates]\nRepo=user/repository");
    else if (checking) body = T(L"Looking for updates…");
    else if (!error.empty()) body = F(T(L"Could not look for updates: {0}"), error);
    else if (newer.empty()) body = checked ? T(L"The port is up to date.") : L"";
    else
        for (auto& r : newer)
            body += F(T(L"Version {0}"), r.tag) + (r.name.empty() || r.name == r.tag ? L"" : L"  —  " + r.name) + L"\n" +
                    plain_notes(r.notes) + L"\n\n";
    IDWriteTextLayout* lay = nullptr;
    g_dw->CreateTextLayout(body.c_str(), (UINT32)body.size(), f_body, w - 60, 10000, &lay);
    if (lay) {
        DWRITE_TEXT_METRICS m = {};
        lay->GetMetrics(&m);
        g_news_scroll = std::max(0.0f, std::min(g_news_scroll, m.height - (h - 50)));
        white(0.88f);
        g_rt->PushAxisAlignedClip(D2D1::RectF(x + 30, y + 25, x + w - 30, y + h - 25), D2D1_ANTIALIAS_MODE_ALIASED);
        g_rt->DrawTextLayout(D2D1::Point2F(x + 30, y + 25 - g_news_scroll), lay, g_brush);
        g_rt->PopAxisAlignedClip();
        lay->Release();
    }
    // Update now / Later / Skip this version (only with a newer release).
    if (!newer.empty()) {
        std::wstring labels[3] = {T(L"Update now"), T(L"Later"), T(L"Skip this version")};
        float bx = x;
        for (int b = 0; b < 3; ++b) {
            float bw = b == 0 ? 230 : 200, by = y + h + 20;
            bool sel = g_update_btn == b;
            hit(bx, by, bw, 48, [b] { g_update_btn = b; }, [b] { g_update_btn = b; on_key(K_OK); });
            white(sel ? 0.95f : 0.14f);
            fill(bx, by, bw, 48, 4);
            if (sel) color(0.04f, 0.10f, 0.25f, 1); else white(0.95f);
            f_body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            text(labels[b], f_body, bx, by, bw, 48);
            f_body->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            f_body->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            bx += bw + 14;
        }
    }
    white(0.65f);
    text(newer.empty() ? T(L"Ⓑ / Esc  Back") : T(L"←→  Choose     ↑↓  Scroll the notes     Ⓐ / Enter  Confirm     Ⓑ / Esc  Back"),
         f_small, 70, 674, 1100, 24);
}

static void draw_updating(float t)
{
    draw_ambient(t, 1);
    draw_header();
    hit_modal([] { on_key(K_OK); on_key(K_BACK); });
    std::lock_guard<std::mutex> l(g_upd.m);
    float w = 760, h = 200, x = (1280 - w) / 2, y = 260;
    draw_panel(x, y, w, h);
    white(1);
    glyph(0xE895, f_icon, x + 28, y + 26, 44, 44);
    text(g_upd.error.empty() ? (g_upd.applied ? T(L"Update installed") : g_upd.step) : T(L"The update failed"),
         f_item, x + 84, y + 30, w - 110, 40);
    float frac = g_upd.total ? (float)((double)g_upd.cur / g_upd.total) : 0;
    white(0.15f);
    fill(x + 40, y + 110, w - 80, 8, 4);
    color(0.35f, 0.65f, 1.0f, 1);
    fill(x + 40, y + 110, (w - 80) * (g_upd.applied ? 1.0f : frac), 8, 4);
    white(0.8f);
    std::wstring status = !g_upd.error.empty() ? F(T(L"{0}  (Ⓑ / Esc to go back)"), g_upd.error)
                         : g_upd.applied ? T(L"Ⓐ / Enter: restart the launcher in the new version")
                                         : std::to_wstring((int)(frac * 100)) + L"%";
    text(status, f_small, x + 40, y + 132, w - 80, 50);
}

static void draw_toast()
{
    if (!g_toast_at) return;
    if (g_mode == Mode::Language) { g_toast_at = GetTickCount64(); return; }   // shown once a language is chosen
    std::wstring title = T(L"Update available"),
                 body = F(T(L"Version {0} of the port. Open Updates to see what changed."), g_toast_tag);
    float age = (GetTickCount64() - g_toast_at) / 1000.0f;
    if (age > 8) { g_toast_at = 0; return; }
    float a = std::min(1.0f, std::min(age * 4, (8 - age) * 2));
    float w = 420, h = 84, x = 1280 - w - 40 + (1 - a) * 60, y = 84;
    color(0.03f, 0.09f, 0.22f, 0.95f * a);
    fill(x, y, w, h, 6);
    color(0.35f, 0.65f, 1.0f, a);
    fill(x, y, 5, h, 2);
    white(a);
    glyph(0xE895, f_icon_small, x + 14, y + 10, 40, 40);
    text(title, f_body, x + 60, y + 12, w - 76, 26);
    white(0.8f * a);
    text(body, f_tiny, x + 60, y + 40, w - 76, 40);
}

// First start: the language, each name in its own language; the title follows the focus.
static int g_lang_pick = g_lang;
static bool g_only_language = false;   // --language: asks, saves and closes (run.py)
static void draw_language(float t)
{
    draw_ambient(t, 1);
    int rows = choice_rows(LANG_COUNT), cols = (LANG_COUNT + rows - 1) / rows;
    float row_h = 52, w = 1000, h = 104 + row_h * rows, x = (1280 - w) / 2, y = 60, cell = (w - 40) / cols;
    draw_panel(x, y, w, h);
    white(1);
    glyph(0xE774, f_icon_small, x + 24, y + 22, 40, 40);
    text(T(L"Choose the language"), f_item, x + 74, y + 26, w - 100, 34);
    for (int i = 0; i < LANG_COUNT; ++i) {
        float rx = x + 20 + i / rows * cell, ry = y + 84 + i % rows * row_h;
        bool sel = i == g_lang_pick;
        hit(rx, ry, cell - 6, row_h - 6, [i] {
            if (g_lang_pick != i) { g_lang_pick = i; set_language(i, false); }
        }, [] { on_key(K_OK); });
        if (sel) { white(0.95f); fill(rx, ry, cell - 6, row_h - 6, 3); color(0.04f, 0.10f, 0.25f, 1); }
        else white(0.92f);
        f_item->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        text(kLangs[i].name, f_item, rx + 20, ry, cell - 30, row_h - 6);
        f_item->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
    white(0.65f);
    text(T(L"↑↓  Choose        Ⓐ / Enter  Confirm"), f_small, 70, 660, 1100, 24);
}

static void poll_install()
{
    if (g_mode != Mode::Installing) return;
    {
        std::lock_guard<std::mutex> l(g_chk.m);
        if (g_chk.finished) {   // the check is in: the player decides
            g_chk.finished = false;
            {
                std::lock_guard<std::mutex> g(g_inst.m);
                g_inst.running = false;
            }
            g_confirm_btn = g_chk.verdict == L"ok" ? 0 : 1;   // a warning: Cancel has the focus
            g_mode = Mode::Confirm;
            return;
        }
    }
    std::wstring done, error, warn;
    {
        std::lock_guard<std::mutex> l(g_inst.m);
        if (!g_inst.finished) return;
        g_inst.finished = false;
        done = g_inst.done;
        error = g_inst.error;
        warn = g_inst.warn;
    }
    scan_games();
    build_settings();
    Mode back = g_install_from == Mode::Addons ? Mode::Addons : Mode::Home;
    if (!error.empty()) message(T(L"The installation was not completed"), error, back);
    else if (!warn.empty())
        message(T(L"Warning"), F(T(L"The package was installed in:\n{0}"), done) + L"\n\n" + warn, back);
    else message(T(L"Installation complete"), F(T(L"The package was installed in:\n{0}"), done), back);
    g_row = Row::Games;
}

static void render()
{
    if (!g_rt) create_target();
    ULONGLONG now = GetTickCount64();
    float dt = g_last ? std::min(0.1f, (now - g_last) / 1000.0f) : 0.016f;
    g_last = now;
    float t = (now - g_t0) / 1000.0f;
    poll_install();

    D2D1_SIZE_F sz = g_rt->GetSize();
    g_w = sz.width;
    g_h = sz.height;
    g_scale = std::min(g_w / 1280, g_h / 720);
    g_ox = (g_w - 1280 * g_scale) / 2;
    g_oy = (g_h - 720 * g_scale) / 2;
    g_hits.clear();
    g_rt->BeginDraw();
    g_rt->Clear(D2D1::ColorF(0.01f, 0.05f, 0.15f));
    g_rt->SetTransform(D2D1::Matrix3x2F::Scale(g_scale, g_scale) * D2D1::Matrix3x2F::Translation(g_ox, g_oy));
    switch (g_mode) {
    case Mode::Home: draw_home(t, dt); break;
    case Mode::Settings: draw_settings(t, dt); break;
    case Mode::Choice: draw_settings(t, dt); draw_choice(); break;
    case Mode::Installing: draw_installing(t); break;
    case Mode::Addons: draw_addons(t); break;
    case Mode::Update: draw_update(t); break;
    case Mode::About: draw_about(t); break;
    case Mode::Updating: draw_updating(t); break;
    case Mode::Language: draw_language(t); break;
    case Mode::Confirm:
        if (g_install_from == Mode::Addons) draw_addons(t); else draw_home(t, dt);
        draw_confirm(t);
        break;
    case Mode::Dlss:
        if (g_dlss_back == Mode::Settings) draw_settings(t, dt); else draw_home(t, dt);
        draw_dlss(t);
        break;
    case Mode::Message:
        if (g_msg_back == Mode::Settings) draw_settings(t, dt);
        else if (g_msg_back == Mode::Addons) draw_addons(t);
        else draw_home(t, dt);
        draw_message(t);
        break;
    }
    draw_toast();
    if (g_rt->EndDraw() == D2DERR_RECREATE_TARGET) release_target();
}

// ------------------------------------------------------------------ input


static void open_settings(int section)
{
    load_config();
    build_settings();
    g_mode = Mode::Settings;
    g_settings_level = section < 0 ? 0 : 1;
    g_sec = std::max(0, section);
    g_item = 0;
}

static void on_key(Key k)
{
    switch (g_mode) {
    case Mode::Message:
        if (k == K_OK || k == K_BACK) g_mode = g_msg_back;
        return;
    case Mode::Installing:
        return;
    case Mode::Dlss: {
        bool running, done, failed;
        {
            std::lock_guard<std::mutex> l(g_dlss.m);
            running = g_dlss.running; done = g_dlss.done; failed = !g_dlss.error.empty();
        }
        if (running) return;
        int buttons = done ? 1 : failed ? 2 : 3;
        auto close = [] { build_settings(); g_mode = g_dlss_back; };
        if (k == K_LEFT) g_dlss_btn = std::max(0, g_dlss_btn - 1);
        else if (k == K_RIGHT) g_dlss_btn = std::min(buttons - 1, g_dlss_btn + 1);
        else if (k == K_BACK) { if (!done && !failed) dlss_answered(); close(); }
        else if (k == K_OK) {
            if (done || g_dlss_btn == buttons - 1) { if (!done && !failed) dlss_answered(); close(); }
            else if (g_dlss_btn == 0) download_dlss();
            else ShellExecuteW(g_hwnd, L"open", kDlssLicense, nullptr, nullptr, SW_SHOWNORMAL);
        }
        return;
    }
    case Mode::Confirm: {
        bool refuse;
        std::wstring pkg;
        {
            std::lock_guard<std::mutex> l(g_chk.m);
            refuse = g_chk.verdict == L"refuse";
            pkg = g_chk.pkg;
        }
        Mode back = g_install_from == Mode::Addons ? Mode::Addons : Mode::Home;
        if (k == K_LEFT || k == K_RIGHT) { if (!refuse) g_confirm_btn = k == K_LEFT ? 0 : 1; }
        else if (k == K_BACK) g_mode = back;
        else if (k == K_OK) {
            if (refuse || g_confirm_btn == 1) g_mode = back;
            else start_install(pkg);
        }
        return;
    }
    case Mode::Language:
        if (k == K_UP || k == K_DOWN || k == K_LEFT || k == K_RIGHT) {
            move_choice(g_lang_pick, LANG_COUNT, k);
            set_language(g_lang_pick, false);   // a preview: the title in the focused language
        } else if (k == K_OK) {
            set_language(g_lang_pick, true);
            if (g_only_language) { PostMessageW(g_hwnd, WM_CLOSE, 0, 0); return; }
            g_mode = Mode::Home;
            build_settings();
            offer_dlss();
        }
        return;
    case Mode::Addons: {
        int n = g_game < (int)g_games.size() ? (int)g_games[g_game].addons.size() : 0;
        if (k == K_UP) g_addon = (g_addon + n) % (n + 1);
        else if (k == K_DOWN) g_addon = (g_addon + 1) % (n + 1);
        else if (k == K_BACK) g_mode = Mode::Home;
        else if (k == K_OK) {
            if (g_addon == n) install_package();
            else message(g_games[g_game].addons[g_addon].title,
                         F(T(L"Installed in:\n{0}"), g_games[g_game].addons[g_addon].dir), Mode::Addons);
        }
        return;
    }
    case Mode::About:
        if (k == K_BACK) g_mode = Mode::Home;
        else if (k == K_OK) open_support();
        return;
    case Mode::Update:
        if (k == K_BACK) g_mode = Mode::Home;
        else if (k == K_UP) g_news_scroll -= 60;
        else if (k == K_DOWN) g_news_scroll += 60;
        else if (update_pending()) {
            if (k == K_LEFT) g_update_btn = std::max(0, g_update_btn - 1);
            else if (k == K_RIGHT) g_update_btn = std::min(2, g_update_btn + 1);
            else if (k == K_OK) {
                if (g_update_btn == 0) apply_update();
                else { if (g_update_btn == 2) skip_update(); g_mode = Mode::Home; }
            }
        }
        return;
    case Mode::Updating: {
        bool applied, failed;
        {
            std::lock_guard<std::mutex> l(g_upd.m);
            applied = g_upd.applied;
            failed = !g_upd.error.empty() && !g_upd.applying;
        }
        if (applied && k == K_OK) {
            wchar_t exe[MAX_PATH];
            GetModuleFileNameW(nullptr, exe, MAX_PATH);
            spawn(quote(exe), {}, nullptr);
            PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
        } else if (failed && k == K_BACK) g_mode = Mode::Update;
        return;
    }
    case Mode::Choice: {
        const Setting& s = g_sections[g_sec].items[g_item];
        int n = (int)s.choices.size();
        if (k == K_OK) {
            if (s.key == L"language") set_language(g_choice, true);
            else cfg_set(s.key, s.choices[g_choice].value);
            g_mode = Mode::Settings;
        }
        else if (k == K_BACK) g_mode = Mode::Settings;
        else move_choice(g_choice, n, k);
        return;
    }
    case Mode::Settings: {
        if (g_settings_level == 0) {
            int n = (int)g_sections.size();
            if (k == K_UP) g_sec = (g_sec + n - 1) % n;
            else if (k == K_DOWN) g_sec = (g_sec + 1) % n;
            else if (k == K_OK || k == K_RIGHT) { g_settings_level = 1; g_item = 0; }
            else if (k == K_BACK) g_mode = Mode::Home;
        } else {
            auto& items = g_sections[g_sec].items;
            int n = (int)items.size();
            if (k == K_UP) g_item = (g_item + n - 1) % n;
            else if (k == K_DOWN) g_item = (g_item + 1) % n;
            else if (k == K_OK) {
                const Setting& s = items[g_item];
                if ((s.key == L"ue4_dlss" || s.key == L"cg_render_scale") && dlss_missing()) { open_dlss(Mode::Settings); return; }
                std::wstring why = s.disabled ? s.disabled() : L"";
                if (!why.empty()) { message(s.label, why, Mode::Settings); return; }
                std::wstring cur = setting_get(s);
                g_choice = 0;
                for (int i = 0; i < (int)s.choices.size(); ++i) if (s.choices[i].value == cur) g_choice = i;
                g_mode = Mode::Choice;
            } else if (k == K_BACK || k == K_LEFT) g_settings_level = 0;
        }
        return;
    }
    case Mode::Home: break;
    }
    int count = (int)g_games.size() + 1;
    bool on_game = g_game < (int)g_games.size();
    if (k == K_START && !g_games.empty()) { start_game(); return; }
    switch (g_row) {
    case Row::Functions:
        if (k == K_LEFT) g_func = std::max(0, g_func - 1);
        else if (k == K_RIGHT) g_func = std::min(kFunctionCount - 1, g_func + 1);
        else if (k == K_DOWN || k == K_BACK) g_row = Row::Games;
        else if (k == K_OK) {
            if (g_func == 0) install_package();
            else if (g_func == 1) open_updates();
            else if (g_func == 2) open_settings(-1);
            else if (g_func == 3) g_mode = Mode::About;
            else PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
        }
        break;
    case Row::Games:
        if (k == K_LEFT) g_game = std::max(0, g_game - 1);
        else if (k == K_RIGHT) g_game = std::min(count - 1, g_game + 1);
        else if (k == K_UP) g_row = Row::Functions;
        else if (k == K_DOWN && on_game) { g_row = Row::Actions; g_action = 0; }
        else if (k == K_OK) { if (on_game) start_game(); else install_package(); }
        break;
    case Row::Actions:
        if (k == K_LEFT) g_action = std::max(0, g_action - 1);
        else if (k == K_RIGHT) g_action = std::min(2, g_action + 1);
        else if (k == K_UP || k == K_BACK) g_row = Row::Games;
        else if (k == K_OK) {
            if (g_action == 0) start_game();
            else if (g_action == 1) open_addons();
            else open_settings(-1);
        }
        break;
    }
}

// XInput, loaded at run time (xinput1_4 on Windows 8+, else 9_1_0).
typedef DWORD(WINAPI* XInputGetStateFn)(DWORD, XINPUT_STATE*);
static XInputGetStateFn g_xget = nullptr;

static void poll_pad()
{
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        HMODULE m = LoadLibraryW(L"xinput1_4.dll");
        if (!m) m = LoadLibraryW(L"xinput9_1_0.dll");
        if (m) g_xget = (XInputGetStateFn)GetProcAddress(m, "XInputGetState");
    }
    if (!g_xget || !IsWindowVisible(g_hwnd) || GetForegroundWindow() != g_hwnd) return;
    static WORD prev = 0;
    static ULONGLONG next_repeat = 0;
    static int held_dir = -1;
    WORD b = 0;
    for (DWORD i = 0; i < 4; ++i) {
        XINPUT_STATE s;
        if (g_xget(i, &s) == ERROR_SUCCESS) {
            b |= s.Gamepad.wButtons;
            if (s.Gamepad.sThumbLX < -16000) b |= XINPUT_GAMEPAD_DPAD_LEFT;
            if (s.Gamepad.sThumbLX > 16000) b |= XINPUT_GAMEPAD_DPAD_RIGHT;
            if (s.Gamepad.sThumbLY > 16000) b |= XINPUT_GAMEPAD_DPAD_UP;
            if (s.Gamepad.sThumbLY < -16000) b |= XINPUT_GAMEPAD_DPAD_DOWN;
        }
    }
    WORD pressed = b & ~prev;
    prev = b;
    if (pressed & XINPUT_GAMEPAD_A) on_key(K_OK);
    if (pressed & XINPUT_GAMEPAD_B) on_key(K_BACK);
    if (pressed & XINPUT_GAMEPAD_START) on_key(K_START);
    static const WORD dirs[4] = {XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT, XINPUT_GAMEPAD_DPAD_UP,
                                 XINPUT_GAMEPAD_DPAD_DOWN};
    ULONGLONG now = GetTickCount64();
    int dir = -1;
    for (int i = 0; i < 4; ++i) if (b & dirs[i]) dir = i;
    if (dir < 0) { held_dir = -1; return; }
    if (dir != held_dir) { held_dir = dir; next_repeat = now + 400; on_key((Key)dir); }
    else if (now >= next_repeat) { next_repeat = now + 120; on_key((Key)dir); }
}

static void toggle_fullscreen()
{
    static WINDOWPLACEMENT wp = {sizeof wp};
    LONG style = GetWindowLongW(g_hwnd, GWL_STYLE);
    if (style & WS_OVERLAPPEDWINDOW) {
        MONITORINFO mi = {sizeof mi};
        GetWindowPlacement(g_hwnd, &wp);
        GetMonitorInfoW(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        SetWindowLongW(g_hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(g_hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(g_hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(g_hwnd, &wp);
        SetWindowPos(g_hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_SIZE:
        if (g_rt) g_rt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        return 0;
    case WM_MOUSEMOVE: case WM_LBUTTONUP: {
        // Client pixels -> the 1280x720 design space.
        float x = ((short)LOWORD(lp) - g_ox) / g_scale, y = ((short)HIWORD(lp) - g_oy) / g_scale;
        static LPARAM last = -1;
        if (m == WM_MOUSEMOVE) {
            if (lp == last) return 0;   // Windows repeats it without movement
            last = lp;
            g_hover_func = -1;
            if (const Hit* t = hit_at(x, y)) if (t->hover) t->hover();
        } else if (const Hit* t = hit_at(x, y)) {
            auto click = t->click;   // the action may change the screen (and the list)
            if (t->hover) t->hover();
            if (click) click();
        }
        return 0;
    }
    case WM_RBUTTONUP: case WM_XBUTTONUP:
        on_key(K_BACK);
        return m == WM_XBUTTONUP ? TRUE : 0;
    case WM_MOUSEWHEEL: {
        bool up = GET_WHEEL_DELTA_WPARAM(wp) > 0;
        if (g_mode == Mode::Home && g_row != Row::Functions) { g_row = Row::Games; on_key(up ? K_LEFT : K_RIGHT); }
        else on_key(up ? K_UP : K_DOWN);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(h, &pt);
            const Hit* t = hit_at((pt.x - g_ox) / g_scale, (pt.y - g_oy) / g_scale);
            SetCursor(LoadCursor(nullptr, t && t->click && t->w < 9000 ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_KEYDOWN:
        switch (wp) {
        case VK_LEFT: on_key(K_LEFT); break;
        case VK_RIGHT: on_key(K_RIGHT); break;
        case VK_UP: on_key(K_UP); break;
        case VK_DOWN: on_key(K_DOWN); break;
        case VK_RETURN: case VK_SPACE: on_key(K_OK); break;
        case VK_ESCAPE: case VK_BACK: on_key(K_BACK); break;
        case VK_F11: toggle_fullscreen(); break;
        }
        return 0;
    case WM_APP + 1: {   // the game ended
        CloseHandle(g_game_proc);
        g_game_proc = nullptr;
        ShowWindow(h, SW_SHOW);
        SetForegroundWindow(h);
        load_config();
        DWORD code = (DWORD)wp, ran = (DWORD)lp;
        if (code != 0 && ran < 60000)
            message(T(L"The game closed with an error"),
                    F(T(L"Last lines of the log ({0}):\n\n{1}"), g_game_log, log_tail(g_game_log, 12)), Mode::Home);
        return 0;
    }
    case WM_CLOSE:
        if (g_game_proc) return 0;   // hidden while the game runs
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    find_port();
    // --language <config>: only the question, for a start without this launcher (run.py).
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv && argc > 2 && std::wstring(argv[1]) == L"--language") { g_only_language = true; g_config = argv[2]; }
    load_config();
    load_language();
    detect_system();
    scan_games();
    build_settings();
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2d);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&g_dw);
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_wic));
    create_formats();
    if (!g_lang_chosen || g_only_language) {
        if (!g_lang_chosen) set_language(windows_language(), false);
        g_lang_pick = g_lang;
        g_mode = Mode::Language;
    } else {
        // A .pkg given to the launcher (dropped on its icon, "Open with"): checked as if chosen.
        if (argv && argc > 1 && file_exists(argv[1])) check_package(argv[1]);
        offer_dlss();
    }
    if (argv) LocalFree(argv);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, L"APPICON");
    wc.lpszClassName = L"ps4port_launcher";
    RegisterClassW(&wc);
    UINT dpi = GetDpiForSystem();
    int w = MulDiv(1280, dpi, 96), hgt = MulDiv(720, dpi, 96);
    RECT r = {0, 0, w, hgt};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    std::wstring title = g_games.empty() ? L"PS4 Port" : g_games[0].title;
    g_hwnd = CreateWindowW(wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                           r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;   // a dark title bar, as the menu is
    DwmSetWindowAttribute(g_hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    ShowWindow(g_hwnd, show);
    if (!g_only_language) start_update_check(true);
    // A build from before an update leaves its old executable behind: removed now.
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    DeleteFileW((std::wstring(self) + L".old").c_str());

    MSG msg;
    for (;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return 0;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (IsWindowVisible(g_hwnd) && !IsIconic(g_hwnd)) {
            poll_pad();
            render();   // waits for the display's refresh
        } else {
            Sleep(50);
        }
    }
}
