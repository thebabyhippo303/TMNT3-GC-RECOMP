// SPDX-License-Identifier: GPL-3.0-only
// The Nimbus Recompilation Project: the launcher of one game or several, for Linux and Windows. SDL3 and the Lato fonts are built in.
// It takes the player's own disc and HD packs in whatever they are kept (tnrp_import.c), keeps the player's settings where the renderer keeps them
// (tnrp_settings.hpp) and starts Kami-No-Shinden with them (tnrp_game.hpp).

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "tnrp_bundle.hpp"
#include "tnrp_disc.hpp"
#include "tnrp_game.hpp"
#include "tnrp_job.hpp"
#include "tnrp_pack.hpp"
#include "tnrp_settings.hpp"
#include "tnrp_theme.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace tnrp;
using namespace tnrp::ui;

namespace {

enum class Tab { Play = 0, Display, Controls, Lan };
constexpr int kTabs = 4;
enum class Panel { None, About, Ended, Pack, Find };

// What a file or folder window of the system answered, from whatever thread it answers.
struct Picked {
    std::mutex mu;
    std::string disc, pack, shaders, error;
} g_picked;

void picked(std::string Picked::* where, const char* const* list) {
    std::lock_guard<std::mutex> lk(g_picked.mu);
    if (!list) g_picked.error = SDL_GetError();
    else if (list[0] && list[0][0]) g_picked.*where = list[0];
}
void SDLCALL on_disc_picked(void*, const char* const* list, int) { picked(&Picked::disc, list); }
void SDLCALL on_pack_picked(void*, const char* const* list, int) { picked(&Picked::pack, list); }
void SDLCALL on_shaders_picked(void*, const char* const* list, int) { picked(&Picked::shaders, list); }

fs::path exe_dir() {
    const char* base = SDL_GetBasePath();
    return base && *base ? fs::u8path(base).lexically_normal() : fs::current_path();
}

// Where this system keeps the data of programs, or an empty path.
fs::path data_home() {
#if defined(_WIN32)
    if (const std::string la = env("LOCALAPPDATA"); !la.empty()) return fs::u8path(la);
#else
    if (const std::string xdg = env("XDG_DATA_HOME"); !xdg.empty()) return fs::u8path(xdg);
    if (const std::string home = env("HOME"); !home.empty()) return fs::u8path(home) / ".local" / "share";
#endif
    return {};
}

fs::path default_work_dir(const std::string& slug) {
    if (const std::string set = env("TNRP_WORK"); !set.empty()) return fs::u8path(set);
    const fs::path data = data_home();
    if (data.empty()) return exe_dir() / "work";
#if defined(_WIN32)
    return data / "TNRP" / fs::u8path(slug) / "work";
#else
    return data / ("tnrp-" + slug);
#endif
}

// An earlier release of this program kept everything in another folder. Saves, disc, HD pack and settings come along once, while this one has none
// of its own. The old ones stay. Returns what went wrong, or "".
std::string bring_along(const fs::path& work_dir, const fs::path& session, const GameManifest& meta, Ini& mine, Ini& shared) {
    if (meta.saves_before.empty() || mine.has("brought")) return "";
    std::error_code ec, bad;
    const fs::path from = data_home() / fs::u8path(meta.saves_before), to = work_dir / "saves";
    if (fs::is_directory(from, ec) && (!fs::is_directory(to, ec) || fs::is_empty(to, ec))) {
        fs::create_directories(to, ec);
        for (const auto& e : fs::directory_iterator(from, ec)) {
            std::error_code one;
            fs::copy(e.path(), to / e.path().filename(), fs::copy_options::recursive | fs::copy_options::skip_existing, one);
            if (one) bad = one;
        }
    }
    const fs::path before = from.parent_path().parent_path();                       // its saves were in saves/<code>
    const std::string old = file_text(before / "launcher-settings.json");
    const std::string pack = json_get_string(json_object(old, "texture_packs"), meta.id), host = json_get_string(old, "lan_host");
    std::vector<std::string> discs = {json_get_string(json_object(old, "discs"), meta.id), json_get_string(old, "disc")};     // its first launchers kept a single one,
    for (const auto& e : fs::directory_iterator(before / "disc", ec)) discs.push_back(e.path().u8string());                   // and its setup put discs in here
    for (const auto& d : discs) {
        DiscInfo is;
        if (!mine.has("disc") && !d.empty() && inspect_disc(d, {meta}, is) == 0) mine.set({{"disc", d}});
    }
    if (!discs[0].empty() && !mine.has("disc")) mine.set({{"disc", discs[0]}});                                               // not there right now: it says so
    if (!host.empty() && !shared.has("lan_host")) shared.set({{"lan_host", host}});
    if (!pack.empty() && !mine.has("hd_pack")) mine.set({{"hd_pack", pack}});
    for (const char* f : {"settings.ini", "performance.ini"}) {
        const fs::path was = before / "eop" / "user" / f, now = session / "user" / f;
        if (!fs::is_regular_file(was, ec) || fs::exists(now, ec)) continue;
        fs::create_directories(now.parent_path(), ec);
        fs::copy_file(was, now, ec);
        if (ec) return "The settings of the earlier release could not be copied (" + ec.message() + "). The next start tries again.";
    }
    if (bad) return "Not all saves of the earlier release could be copied (" + bad.message() + "). They are still where they were.";
    mine.set({{"brought", "1"}});
    return "";
}

// Cores are built for processors from about 2013 on.
bool newer_cpu() {
#if defined(__x86_64__)
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("bmi2") && __builtin_cpu_supports("fma");
#else
    return true;
#endif
}

fs::path resolve_app_dir(const fs::path& launcher_dir) {
    if (const std::string set = env("TNRP_APP_DIR"); !set.empty()) return fs::u8path(set);
    if (fs::exists(launcher_dir.parent_path() / "bin")) return launcher_dir.parent_path();
    return launcher_dir;
}

bool open_in_os(const fs::path& what) {
#if defined(_WIN32)
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", what.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
#else
    std::string url = "file://";
    for (const unsigned char c : what.u8string()) {
        char hex[4];
        if (std::isalnum(c) || std::strchr("/-_.~", c)) url += char(c);
        else { std::snprintf(hex, sizeof hex, "%%%02X", c); url += hex; }
    }
    return SDL_OpenURL(url.c_str());
#endif
}

// How this device calls itself on the LAN.
std::string device_name() {
#if defined(_WIN32)
    return env("COMPUTERNAME");
#else
    char name[256] = "";
    gethostname(name, sizeof name - 1);
    return name;
#endif
}

// Draw a crisp pill badge with optional glowing status dot.
void draw_pill(SDL_Renderer* r, const FontAtlas& font, float x, float y, const std::string& text,
               Color bg, Color border, Color fg, bool dot = false, Color dot_col = kMint) {
    const float pad_x = 12.f, dot_r = dot ? 4.f : 0.f, dot_gap = dot ? 14.f : 0.f;
    const float tw = font.measure(text);
    const float h = font.px + 11.f;
    const float w = pad_x * 2.f + dot_gap + tw;
    fill_rrect(r, {x, y, w, h}, h * 0.5f, bg, with_a(bg, bg.a * 0.86f));
    stroke_rrect(r, {x, y, w, h}, h * 0.5f, 1.0f, border);
    if (dot) {
        draw_circle_filled(r, x + pad_x + dot_r, y + h * 0.5f, dot_r * 2.0f, with_a(dot_col, 0.32f), with_a(dot_col, 0.f), 16);
        draw_circle_filled(r, x + pad_x + dot_r, y + h * 0.5f, dot_r, dot_col, dot_col, 16);
    }
    font.draw(r, x + pad_x + dot_gap, y + (h - font.px) * 0.5f - 1.f, text, fg);
}

// Extract game ID (nimbus_get_module()->game at offset +12) and optional nimbus_game_title
// directly from the compiled core binary (.so / .dll) without executing game code.
void probe_core_identity(const fs::path& app_dir, GameManifest& meta) {
    if (meta.core.empty() || (!newer_cpu() && meta.core_base.empty())) return;
    fs::path cp = app_dir / fs::u8path(meta.core);
    if (!fs::is_regular_file(cp)) return;
    SDL_SharedObject* obj = SDL_LoadObject(cp.u8string().c_str());
    if (!obj) return;
    using GetModFn = const uint8_t* (*)();
    auto fn = reinterpret_cast<GetModFn>(SDL_LoadFunction(obj, "nimbus_get_module"));
    if (!fn) fn = reinterpret_cast<GetModFn>(SDL_LoadFunction(obj, "staticrecomp_get_module"));
    if (fn) {
        const uint8_t* mod = fn();
        if (mod) {
            std::string gid;
            for (int i = 0; i < 8 && mod[12 + i] != 0; ++i) {
                unsigned char c = mod[12 + i];
                if (c >= 32 && c < 127) gid.push_back(static_cast<char>(std::toupper(c)));
            }
            if (gid.size() >= 4 && (meta.id.empty() || meta.id == "GAME00")) {
                meta.id = gid;
            }
        }
    }
    const char* title_sym = reinterpret_cast<const char*>(SDL_LoadFunction(obj, "nimbus_game_title"));
    if (title_sym && title_sym[0]) {
        std::string core_title;
        for (int i = 0; i < 128 && title_sym[i] != 0; ++i) {
            unsigned char c = static_cast<unsigned char>(title_sym[i]);
            if (c >= 32 && c < 127) core_title.push_back(static_cast<char>(c));
        }
        if (!core_title.empty() && (meta.title.empty() || meta.title == meta.id || meta.title == "GameCube Title")) {
            meta.title = core_title;
        }
    }
    SDL_UnloadObject(obj);
}

// What tells the games of a program apart: of "Hero Story: Dawn" and "Hero Story: Dusk", "Dawn" and "Dusk".
std::vector<std::string> short_titles(const std::vector<GameManifest>& games) {
    size_t same = games[0].title.size();
    for (const auto& g : games) {
        size_t k = 0;
        while (k < same && k < g.title.size() && g.title[k] == games[0].title[k]) ++k;
        same = k;
    }
    while (same > 0 && games[0].title[same - 1] != ' ') --same;         // whole words only
    std::vector<std::string> out;
    for (const auto& g : games) out.push_back(same < g.title.size() ? g.title.substr(same) : g.title);
    return out;
}

}  // namespace

namespace {

constexpr const char* kFormats = "ISO, GCM, NKit, RVZ, WIA, CISO, GCZ, ZIP, 7z or RAR";
constexpr const char* kSizes[] = {"640 x 480", "1280 x 960", "1920 x 1440", "2560 x 1920", "3200 x 2400", "3840 x 2880"};
constexpr const char* kNoDisc = "There is no disc image in this archive.";

constexpr std::pair<const char*, const char*> kKeys[] = {
    {"Arrow keys", "Control stick"}, {"X", "A"}, {"Z", "B"}, {"C / S", "X / Y"}, {"D", "Z"}, {"Q / W", "L / R"},
    {"I J K L", "C-stick"}, {"T F G H", "D-pad"}, {"Return", "Start"}, {"F1 / Escape", "Game menu"},
    {"Back + Start", "Game menu, any controller"}, {"F3", "Performance display"}, {"F11", "Full screen"}};

enum Id {
    kNone = 0, kPlay, kTwo, kDisc, kStopImport, kTextures, kMovies, kFolder, kFind,
    kTabFirst, kTabLast = kTabFirst + kTabs - 1,
    kScale1, kScale6 = kScale1 + 5, kFullscreen, kVsync, kHud, kVolDown, kVolUp, kExportShaders,
    kPadBack, kPadNext, kAbout,
    kHost, kJoin, kHostBox, kNameBox,
    kClosePanel, kOpenLog, kPackFile, kPackFolder, kPackRemove,
    kFindStop, kFindAll, kFindAgain,
    kGamePrev, kGameNext,
    kFoundFirst,                        // the rows of Find my files
    kGameFirst = kFoundFirst + TNRP_FIND_MAX    // and one more for each further game
};

struct Hit { Rect rc; int id; };

struct App {
    fs::path base, app_dir, program_dir, session;
    GameManifest program;
    std::vector<GameManifest> games;
    std::vector<std::string> names;
    size_t cur = 0, game_scroll = 0, game_vis = 3;
    Rect game_bar_rc{};
    bool several = false;

    Ini own, shared;                    // this game's (disc, packs), and the program's (last game, LAN)
    Picture picture;
    DiscInfo disc;
    PackCheck textures, movies;
    Import import;
    Search search;
    std::vector<int> wanted;            // what is still to be taken in of what was found
    int found_all = 0, found_good = 0, found_top = 0, found_vis = 1;
    size_t found_back = 0;              // the game that was shown before
    std::string found_note;
    std::vector<int> news;              // the rows "Take in all new" means
    std::vector<bool> have;             // for each row: it is the linked one
    bool found_look = false;            // both have to be looked up again
    bool dropped = false;               // the file was dropped on the window: an archive without a disc may be an HD pack
    Game game;

    std::string status, lan_host, lan_name;
    bool status_bad = false;
    Tab tab = Tab::Play;
    Panel panel = Panel::None;
    bool pack_is_movies = false;
    int editing = kNone;                // the text box being typed in

    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    FontBank fonts;
    GameArtTheme art;
    std::vector<SDL_Gamepad*> pads;
    std::vector<Hit> hits;
    int focus = kPlay;
    bool show_focus = false, mouse_down = false, quit = false;
    float mx = -1.f, my = -1.f;

    const GameManifest& meta() const { return games[cur]; }
    fs::path folder(size_t i) const { return several ? program_dir / fs::u8path(games[i].id) : program_dir; }
    fs::path core_file() const { return meta().core.empty() ? fs::path{} : app_dir / fs::u8path(meta().core); }
    bool core_ok() const { std::error_code ec; return !meta().core.empty() && fs::is_regular_file(core_file(), ec); }
    bool ready() const { return disc.valid && core_ok() && !game.running() && !importing(); }
    bool importing() const { return import.running() && import.game == cur; }
    void say(const std::string& text, bool bad = false) { status = text; status_bad = bad; }
    void keep(bool written) { if (!written) say("The settings can't be written. Is the disk full?", true); }

    // ---- games, discs and packs
    void show_game(size_t i) {
        cur = i;
        if (cur < game_scroll) game_scroll = cur;
        else if (game_vis > 0 && cur >= game_scroll + game_vis) game_scroll = cur + 1 - game_vis;
        own = Ini(folder(i) / "launcher.ini");
        const std::string bad = bring_along(folder(i), session, meta(), own, shared);
        disc = DiscInfo{};
        const int is = inspect_disc(own.text("disc"), games, disc);
        if (is >= 0 && size_t(is) != i) { disc.valid = false; disc.error = "The linked disc is " + disc.game_id + ", not " + meta().id + "."; }
        look_at_packs();
        art = derive_game_theme(meta().id, meta().title);
        if (several && shared.text("game") != meta().id) keep(shared.set({{"game", meta().id}}));
        status.clear();
        if (!bad.empty()) say(bad, true);
    }
    void look_at_packs() {
        textures = movies = PackCheck{};
        if (const std::string p = own.text("hd_pack"); !p.empty()) textures = check_pack(fs::u8path(p), meta().id, false);
        if (const std::string p = own.text("hd_movies"); !p.empty()) movies = check_pack(fs::u8path(p), meta().id, true);
    }
    // A plain image is used where it lies. What was linked before stays when this one is wrong.
    void link_disc(const std::string& path, const std::string& from = "") {
        DiscInfo d;
        const int is = inspect_disc(path, games, d);
        if (is < 0) { say(d.error, true); return; }
        if (size_t(is) != cur) show_game(size_t(is));
        if (!own.set({{"disc", path}, {"disc_from", from}})) { say("The disc can't be linked: the settings can't be written. Is the disk full?", true); return; }
        std::error_code ec;
        const fs::path unpacked = folder(cur) / "disc" / (meta().id + ".iso");
        if (fs::exists(unpacked, ec) && !fs::equivalent(unpacked, fs::u8path(path), ec)) fs::remove(unpacked, ec);   // nobody needs it any more
        disc = d;
        say("Disc checked: " + (d.title.empty() ? d.game_id : d.title) + " (" + d.game_id + ")");
        focus = kPlay;
    }
    void take_disc(const std::string& path) {
        std::error_code ec;
        const fs::path file = fs::u8path(path);
        if (fs::is_directory(file, ec)) { take_pack(path, false); return; }
        const int kind = tnrp_import_kind(path.c_str());
        if (kind == TNRP_PLAIN) { link_disc(path); return; }
        if (kind < 0) { say("The file can't be opened.", true); return; }
        std::vector<fs::path> homes;
        for (size_t i = 0; i < games.size(); ++i) homes.push_back(folder(i));
        status.clear();
        import.disc(path, games, cur, homes);
        focus = kStopImport;
    }
    void take_pack(const std::string& path, bool is_movies) {
        std::error_code ec;
        const fs::path file = fs::u8path(path);
        if (!fs::is_directory(file, ec)) {
            status.clear();
            import.pack(path, meta(), cur, folder(cur), is_movies);
            focus = kStopImport;
            return;
        }
        const PackCheck c = check_pack(file, meta().id, is_movies);
        if (!c.ok) { say(c.text, true); return; }
        link_pack(c.root.u8string(), is_movies);
    }
    void link_pack(const std::string& path, bool is_movies, const std::string& from = "") {
        const std::string key = is_movies ? "hd_movies" : "hd_pack", before = own.text(key), mine = is_movies ? "hd-movies" : "hd-textures";
        if (!own.set({{key, path}, {key + "_from", from}})) { say("The HD pack can't be linked: the settings can't be written. Is the disk full?", true); return; }
        std::error_code ec;                                         // one this launcher unpacked earlier goes only now
        const fs::path old = fs::u8path(before);
        if (!before.empty() && before != path && old.parent_path() == folder(cur) && old.filename().u8string().rfind(mine, 0) == 0) fs::remove_all(old, ec);
        look_at_packs();
        const PackCheck& c = is_movies ? movies : textures;
        say(path.empty() ? (is_movies ? "HD movies removed." : "HD textures removed.") : (is_movies ? "HD movies linked: " : "HD textures linked: ") + c.text, !path.empty() && !c.ok);
    }
    void import_ended() {
        const bool drop = dropped;
        dropped = false;
        if (import.game != cur) show_game(import.game);
        if (import.kind == Import::Disc) {
            if (import.error.empty()) link_disc(import.result, import.source);
            else if (drop && import.error == kNoDisc) { take_pack(drop_path, false); return; }
            else say(import.error, true);
        } else if (import.error.empty()) link_pack(import.result, import.kind == Import::Movies, import.source);
        else say(import.error, true);
        if (focus == kStopImport) focus = kPlay;
        if (panel == Panel::Find) found_step(import.error.empty() && !status_bad);
    }
    std::string drop_path;

    // ---- find my files
    void find_files() {
        std::vector<std::string> known, drives;
        for (size_t i = 0; i < games.size(); ++i) {
            const Ini one(folder(i) / "launcher.ini");
            for (const char* key : {"disc", "hd_pack", "hd_movies"})
                if (const fs::path p = fs::u8path(one.text(key)); !p.empty() && p.u8string().rfind(program_dir.u8string(), 0) != 0) known.push_back(p.parent_path().u8string());
        }
#if defined(_WIN32)
        const std::string home = env("USERPROFILE");
        for (char c = 'C'; c <= 'Z'; ++c) if (home.empty() || std::toupper(static_cast<unsigned char>(home[0])) != c) drives.push_back(std::string(1, c) + ":/");
#else
        const std::string home = env("HOME"), user = env("USER");
        drives = {"/media/" + user, "/run/media/" + user, "/mnt"};
#endif
        wanted.clear();
        found_all = found_good = found_top = 0;
        found_note.clear();
        search.start(games, home, known, drives, program_dir.u8string());
        panel = Panel::Find;
        focus = kFindStop;
        found_look = true;
    }
    bool linked(int i) const {
        const TnrpFound& f = search.item(i);
        if (size_t(f.game) == cur) return f.what == TNRP_DISC ? disc.valid : f.what == TNRP_TEXTURES ? textures.ok : movies.ok;
        const Ini one(folder(size_t(f.game)) / "launcher.ini");
        std::error_code ec;
        const std::string at = one.text(f.what == TNRP_DISC ? "disc" : f.what == TNRP_TEXTURES ? "hd_pack" : "hd_movies");
        return !at.empty() && fs::exists(fs::u8path(at), ec);
    }
    // Is it this very file that is linked? What was unpacked remembers where it came from.
    bool linked_from(int i) const {
        const TnrpFound& f = search.item(i);
        const char* const keys[] = {"disc", "hd_pack", "hd_movies"};
        const Ini one(folder(size_t(f.game)) / "launcher.ini");
        std::error_code ec;
        return linked(i) && (one.text(std::string(keys[f.what]) + "_from") == f.path || fs::equivalent(fs::u8path(one.text(keys[f.what])), fs::u8path(f.path), ec));
    }
    void look_at_found() {
        news.clear();
        have.assign(size_t(search.count()), false);
        for (int i = 0; i < search.count(); ++i) { have[size_t(i)] = linked_from(i); if (search.best(i, linked(i))) news.push_back(i); }
        found_look = false;
    }
    void take_found(std::vector<int> which) {
        if (which.empty()) return;
        wanted = std::move(which);
        found_all = int(wanted.size());
        found_good = 0;
        found_back = cur;
        found_note.clear();
        focus = kFindStop;
        found_next();
    }
    // One after the other. An archive goes on in the background and comes back here from import_ended.
    void found_next() {
        while (!wanted.empty()) {
            const TnrpFound f = search.item(wanted.front());
            if (size_t(f.game) != cur) show_game(size_t(f.game));
            status.clear();
            status_bad = false;
            if (f.what == TNRP_DISC) take_disc(f.path); else take_pack(f.path, f.what == TNRP_MOVIES);
            focus = kFindStop;
            if (import.running()) return;
            found_step(!status_bad);
            return;
        }
        if (found_all > 1 && cur != found_back) show_game(found_back);
        const std::string sum = std::to_string(found_good) + " of " + std::to_string(found_all) + " linked.";
        found_note = found_note.empty() ? sum : sum + " " + found_note;
        focus = kClosePanel;
        found_look = true;
    }
    void found_step(bool good) {
        if (wanted.empty()) return;
        const fs::path file = fs::u8path(search.item(wanted.front()).path);
        if (good) ++found_good; else found_note += file.filename().u8string() + ": " + status + " ";
        if (status == "Stopped.") wanted.clear(); else wanted.erase(wanted.begin());
        found_next();
    }

    void ask_disc() {
        static const SDL_DialogFileFilter filters[] = {{"GameCube discs and archives", "iso;gcm;rvz;wia;ciso;gcz;zip;7z;rar;bin;img;rom"}, {"All files", "*"}};
        const std::string last = disc.path.empty() ? "" : fs::u8path(disc.path).parent_path().u8string();
        SDL_ShowOpenFileDialog(on_disc_picked, nullptr, win, filters, 2, last.empty() ? nullptr : last.c_str(), false);
    }
    void ask_pack(bool as_folder) {
        static const SDL_DialogFileFilter filters[] = {{"HD pack archives", "zip;7z;rar"}, {"All files", "*"}};
        if (as_folder) SDL_ShowOpenFolderDialog(on_pack_picked, nullptr, win, nullptr, false);
        else SDL_ShowOpenFileDialog(on_pack_picked, nullptr, win, filters, 2, nullptr, false);
    }
    void ask_shaders() {
        std::error_code ec;
        const fs::path src = session / "cache" / "pipeline_cache.db";
        if (!fs::is_regular_file(src, ec) || fs::file_size(src, ec) == 0) {
            say("No shaders have been captured yet. Play the game once first.", true);
            return;
        }
        SDL_ShowOpenFolderDialog(on_shaders_picked, nullptr, win, nullptr, false);
    }
    void export_shaders(const std::string& dest) {
        std::error_code ec;
        const fs::path cache = session / "cache", src = cache / "pipeline_cache.db";
        if (!fs::is_regular_file(src, ec) || fs::file_size(src, ec) == 0) {
            say("No shaders have been captured yet. Play the game once first.", true);
            return;
        }
        std::string clean;
        for (unsigned char c : (several ? program.title : meta().title)) {
            if (std::isalnum(c) || c == ' ' || c == '-' || c == '_') clean.push_back(char(c));
        }
        while (!clean.empty() && clean.back() == ' ') clean.pop_back();
        if (clean.empty()) clean = several ? program.slug : meta().id;
        std::time_t t = std::time(nullptr);
        std::tm lt{};
#if defined(_WIN32)
        localtime_s(&lt, &t);
#else
        localtime_r(&t, &lt);
#endif
        char stamp[32];
        std::snprintf(stamp, sizeof stamp, "%04d-%02d-%02d %02d%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
        const fs::path out_dir = fs::u8path(dest) / fs::u8path(clean + " shaders " + stamp);
        fs::create_directories(out_dir, ec);
        if (ec) { say("That folder can't be written to. Choose another one.", true); return; }
        const fs::path dst = out_dir / "initial_pipeline_cache.db";
        fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        if (ec) { say("The shader cache couldn't be copied there.", true); return; }
        const fs::path wal = cache / "pipeline_cache.db-wal";
        if (fs::is_regular_file(wal, ec) && fs::file_size(wal, ec) > 0) {
            fs::copy_file(wal, out_dir / "initial_pipeline_cache.db-wal", fs::copy_options::overwrite_existing, ec);
        }
        const uint64_t sz = fs::file_size(dst, ec);
        char kb[32];
        if (sz >= (1ull << 20)) std::snprintf(kb, sizeof kb, "%.1f MB", double(sz) / double(1ull << 20));
        else std::snprintf(kb, sizeof kb, "%d KB", int(std::max<uint64_t>(1, (sz + 1023) >> 10)));
        say("Exported shaders to " + out_dir.filename().u8string() + " (" + kb + ").");
    }

    // ---- playing
    void play(const std::string& lan, bool two) {
        if (!disc.valid) { ask_disc(); return; }
        if (game.running() || importing()) return;
#if defined(_WIN32)
        const fs::path host = app_dir / "bin" / "kami-gc.exe", eop_dir = app_dir / "eop" / "bin", eop = eop_dir / "libsagas_live_graphics.dll";
        // The renderer needs Microsoft's Visual C++ runtime, which isn't part of Windows. Without it the game only fails to start.
        for (const wchar_t* dll : {L"vcruntime140.dll", L"vcruntime140_1.dll", L"msvcp140.dll", L"msvcp140_atomic_wait.dll"}) {
            if (HMODULE found = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) { FreeLibrary(found); continue; }
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "One Windows component is missing",
                "This game needs the Microsoft Visual C++ Redistributable (x64), or a newer version of it.\n\n"
                "Install it from Microsoft, then press PLAY again:\nhttps://aka.ms/vs/17/release/vc_redist.x64.exe", win);
            say("Install the Microsoft Visual C++ Redistributable (x64), then press PLAY again.", true);
            return;
        }
        const char* path_var = "PATH"; const char* between = ";";
#else
        const fs::path host = app_dir / "bin" / "kami-gc", eop_dir = app_dir / "eop" / "lib", eop = eop_dir / "libsagas_live_graphics.so";
        const char* path_var = "LD_LIBRARY_PATH"; const char* between = ":";
#endif
        std::error_code ec;
        if (!newer_cpu() && meta().core_base.empty()) { say("This PC's processor is too old for this game. It needs AVX2, which processors have since about 2013.", true); return; }
        for (const fs::path& part : {host, eop, core_file()})
            if (!fs::is_regular_file(part, ec)) { say("A part of this program is missing: " + part.filename().u8string() + ". Download it again.", true); return; }
        if (std::ifstream here(fs::u8path(disc.path), std::ios::binary); !here) { disc.valid = false; disc.error = "The disc can't be opened. It was moved, renamed or deleted."; say(disc.error, true); return; }
        const fs::path mine = folder(cur);
        for (const fs::path& f : {mine / "saves", mine / "states", session}) fs::create_directories(f, ec);
        std::vector<std::string> a = {host.u8string(), "--core", core_file().u8string(), "--disc", disc.path, "--eop", eop.u8string(), "--eop-dir", session.u8string(),
                                      "--save-dir", (mine / "saves").u8string(), "--state-dir", (mine / "states").u8string()};
        auto add = [&](const char* option, const std::string& value) { a.push_back(option); a.push_back(value); };
        if (!meta().rel_images.empty()) add("--rel-images-file", (app_dir / fs::u8path(meta().rel_images)).u8string());
        if (!meta().idle.empty()) add("--idle", meta().idle);
        if (meta().target_fps > 0) add("--target-fps", std::to_string(meta().target_fps));
        if (!meta().shader_seed.empty()) add("--shader-seed", (app_dir / fs::u8path(meta().shader_seed)).u8string());
        if (textures.ok) add("--texture-pack", textures.root.u8string());
        if (movies.ok) add("--movie-pack", movies.root.u8string());
        const std::string name = lan_name.empty() ? device_name() : lan_name;
        if (lan == "host") a.push_back("--lan-host");
        else if (lan == "join") add("--lan-join", lan_host.empty() ? "auto" : lan_host);
        if (!lan.empty() && !name.empty()) add("--lan-name", name);
        // The renderer opens a GameCube window at 640 x 480. As large as this screen has room for, in steps of half that, is what people want to see.
        std::string size = env("SAGAS_WINDOW");
        SDL_Rect room{};
        if (size.empty() && SDL_GetDisplayUsableBounds(win ? SDL_GetDisplayForWindow(win) : SDL_GetPrimaryDisplay(), &room)) {
            const int k = std::clamp(std::min(room.w / 320, (room.h - 48) / 240), 2, 12);       // 48: the title bar
            size = std::to_string(320 * k) + "x" + std::to_string(240 * k);
        }
        const std::string before = env(path_var);
        game.lan = lan;
        const std::string why = game.start(a, {{path_var, eop_dir.u8string() + (before.empty() ? "" : between + before)}, {"NIMBUS_LOCAL_2P", two ? "both" : ""}, {"SAGAS_WINDOW", size},
                                          {"NIMBUS_GAME_TITLE", meta().title}, {"NIMBUS_GAME_ID", meta().id}, {"NIMBUS_ICON", (app_dir / "launcher" / "icon.png").u8string()},
                                          {"SDL_APP_ID", "tnrp-" + program.slug}}, session, mine / "logs");
        if (!why.empty()) { say(why, true); return; }
        panel = Panel::None;
        edit(kNone);                                                // before the window it types in is gone
        if (lan.empty()) step_back();
        else if (lan == "host") say("Waiting for a player to join. You are player 1.");
        else say(lan_host.empty() ? "Looking for a host on your network. You are player 2." : "Joining " + lan_host + ". You are player 2.");
        focus = kHost;
    }
    // The window is closed while a game runs and opened anew after it. Only hidden, it can come back frozen: on Wayland its last picture
    // was never confirmed, and the next one waits for that.
    bool open_window(bool hidden = false) {
        if (!win_w) {                                               // the first time: as large as this screen's own scaling wants it
            float s = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
            SDL_Rect room{0, 0, 1920, 1080};
            SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &room);
            s = std::clamp(s, 1.f, std::max(1.f, std::min(float(room.w) / 1180.f, float(room.h) / 720.f)));
            win_w = int(1120 * s);
            win_h = int(660 * s);
        }
        win = SDL_CreateWindow(program.title.c_str(), win_w, win_h, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (hidden ? SDL_WINDOW_HIDDEN : 0));
        if (win) ren = SDL_CreateRenderer(win, nullptr);
        if (win && !ren) ren = SDL_CreateRenderer(win, "software");
        if (!ren) return false;
        fit_scale();
        if (!fonts.init(ren, bake)) return false;
        if (SDL_Surface* icon = SDL_LoadPNG((app_dir / "launcher" / "icon.png").u8string().c_str())) { SDL_SetWindowIcon(win, icon); SDL_DestroySurface(icon); }
        if (win_x != SDL_WINDOWPOS_UNDEFINED) SDL_SetWindowPosition(win, win_x, win_y);
        SDL_SetWindowMinimumSize(win, int(860 * ui), int(540 * ui));
        SDL_SetRenderVSync(ren, 1);
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        return true;
    }
    void close_window() {
        if (win) { SDL_GetWindowSize(win, &win_w, &win_h); if (!SDL_GetWindowPosition(win, &win_x, &win_y)) win_x = SDL_WINDOWPOS_UNDEFINED; }
        fonts.destroy();
        if (ren) SDL_DestroyRenderer(ren);
        if (win) SDL_DestroyWindow(win);
        ren = nullptr;
        win = nullptr;
    }
    // ui: window units for one of the layout. Where the system doesn't enlarge windows itself (Windows, X11) that is the screen's scaling.
    // bake: screen pixels for one of the layout.
    void fit_scale() {
        const float density = std::max(0.5f, SDL_GetWindowPixelDensity(win)), shown = SDL_GetWindowDisplayScale(win);
        ui = shown > 0.f ? std::clamp(shown / density, 1.f, 4.f) : 1.f;
        int w = 0, h = 0;
        SDL_GetWindowSize(win, &w, &h);
        if (w > 0 && h > 0) ui = std::max(0.5f, std::min({ui, float(w) / 860.f, float(h) / 540.f}));        // never larger than the window has room for
        bake = std::clamp(ui * density, 0.75f, 4.f);
    }
    float ui = 1.f, bake = 1.f;
    int win_w = 0, win_h = 0, win_x = SDL_WINDOWPOS_UNDEFINED, win_y = SDL_WINDOWPOS_UNDEFINED;

    void step_back() {                                              // the game has the screen and the controllers now
        for (SDL_Gamepad* p : pads) SDL_CloseGamepad(p);
        pads.clear();
        close_window();
    }
    void game_ended() {
        picture.read();                                             // the F1 menu may have changed them
        say(game.headline, !game.good);
        if (!game.details.empty()) { panel = Panel::Ended; focus = kClosePanel; }
        else if (focus == kHost && game.lan.empty()) focus = kPlay;
        if (!win && !open_window()) { std::fprintf(stderr, "tnrp-launcher: %s\n", SDL_GetError()); quit = true; return; }
        SDL_RaiseWindow(win);
        int n = 0;
        if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) { for (int i = 0; i < n; ++i) add_pad(ids[i]); SDL_free(ids); }
    }

    // ---- input
    void add_pad(SDL_JoystickID id) {
        if (game.running() && (game.lan.empty() || game.met)) return;
        for (SDL_Gamepad* p : pads) if (SDL_GetGamepadID(p) == id) return;
        if (SDL_Gamepad* p = SDL_OpenGamepad(id)) pads.push_back(p);
    }
    void edit(int box) {
        if (editing && editing != box) keep(shared.set({{"lan_host", lan_host}, {"lan_name", lan_name}}));
        editing = box;
        if (win && box) SDL_StartTextInput(win); else if (win) SDL_StopTextInput(win);
    }
    void type(const char* text) {
        if (!editing || !text) return;
        std::string s(text);
        for (size_t i = 0; i < s.size();) {
            const size_t start = i;
            const uint32_t cp = next_utf8(s, i);
            const size_t len = i - start;
            if (edited().size() + len > 42) break;
            if (editing == kNameBox) {
                if (cp >= 32 && cp != 127) edited().append(s, start, len);
            } else if (cp < 128 && (std::isalnum(static_cast<unsigned char>(cp)) || std::strchr(".:-", char(cp)))) {
                edited().push_back(char(cp));
            }
        }
    }
    std::string& edited() { return editing == kHostBox ? lan_host : lan_name; }
    void go_tab(int t) { edit(kNone); tab = Tab((t + kTabs) % kTabs); focus = kTabFirst + int(tab); }
    void move(float dx, float dy) {                                 // to the nearest button that way
        show_focus = true;
        const Hit* from = nullptr;
        for (const Hit& h : hits) if (h.id == focus) from = &h;
        if (!from) { if (!hits.empty()) focus = hits.front().id; return; }
        const Hit* best = nullptr;
        float least = 1e9f;
        for (const Hit& h : hits) {
            const float x = h.rc.x + h.rc.w / 2 - from->rc.x - from->rc.w / 2, y = h.rc.y + h.rc.h / 2 - from->rc.y - from->rc.h / 2;
            const float ahead = x * dx + y * dy;
            const float gap = dx != 0.f ? std::max({0.f, h.rc.y - from->rc.y - from->rc.h, from->rc.y - h.rc.y - h.rc.h}) : std::max({0.f, h.rc.x - from->rc.x - from->rc.w, from->rc.x - h.rc.x - h.rc.w});
            const float away = ahead + gap * 4.f + std::fabs(dx != 0.f ? y : x) * 0.3f;
            if (ahead > 4.f && away < least) { least = away; best = &h; }
        }
        if (panel == Panel::Find && dy != 0.f && focus >= kFoundFirst && focus < kFoundFirst + TNRP_FIND_MAX) {       // the list goes on beyond what is shown
            const int next = focus - kFoundFirst + (dy > 0.f ? 1 : -1);
            if (next >= 0 && next < search.count()) { focus = kFoundFirst + next; found_top = std::clamp(found_top, std::max(0, next - found_vis + 1), next); return; }
        }
        if (best) focus = best->id;
    }
    void back() {
        if (panel == Panel::Find && search.running()) search.cancel();          // what was found so far stays
        else if (panel == Panel::Find && import.running()) import.cancel();
        else if (panel != Panel::None) press(kClosePanel);
        else if (editing) edit(kNone);
        else if (import.running()) import.cancel();
        else if (game.running()) game.stop();
        else if (tab != Tab::Play) go_tab(0);
    }
    void press(int id) {
        if (id == kNone) { edit(kNone); return; }
        focus = id;
        edit(id == kHostBox || id == kNameBox ? id : kNone);
        if (id == kGamePrev) { if (game_scroll > 0) --game_scroll; return; }
        if (id == kGameNext) { if (game_scroll + game_vis < games.size()) ++game_scroll; return; }
        if (id >= kFoundFirst && id < kFoundFirst + TNRP_FIND_MAX) { take_found({id - kFoundFirst}); return; }
        if (id >= kGameFirst) { if (size_t(id - kGameFirst) != cur && !game.running()) show_game(size_t(id - kGameFirst)); return; }
        if (id >= kTabFirst && id <= kTabLast) { tab = Tab(id - kTabFirst); return; }
        if (id >= kScale1 && id <= kScale6) { keep(picture.set_scale(id - kScale1 + 1)); return; }
        auto pad_menu = [&](int by) {
            const int n = int(std::size(kPadMenus));
            int at = 0;
            for (int i = 0; i < n; ++i) if (picture.pad_menu == kPadMenus[i].first) at = i;
            keep(picture.set_pad_menu(kPadMenus[(at + by + n) % n].first));
        };
        switch (id) {
            case kPlay: play("", false); break;
            case kTwo: play("", true); break;
            case kDisc: ask_disc(); break;
            case kStopImport: import.cancel(); break;
            case kTextures: case kMovies: pack_is_movies = id == kMovies; panel = Panel::Pack; focus = kPackFile; break;
            case kPackFile: case kPackFolder: panel = Panel::None; focus = pack_is_movies ? kMovies : kTextures; ask_pack(id == kPackFolder); break;
            case kPackRemove: panel = Panel::None; focus = pack_is_movies ? kMovies : kTextures; link_pack("", pack_is_movies); break;
            case kFolder: {
                std::error_code ec;
                for (const char* f : {"saves", "states"}) fs::create_directories(folder(cur) / f, ec);
                if (!open_in_os(folder(cur))) say("No file manager opened. The folder is " + folder(cur).u8string(), true);
                break;
            }
            case kFind: case kFindAgain: find_files(); break;
            case kFindStop: if (import.running()) import.cancel(); else search.cancel(); break;
            case kFindAll: take_found(news); break;
            case kFullscreen: keep(picture.set_fullscreen(!picture.fullscreen)); break;
            case kVsync: keep(picture.set_vsync(!picture.vsync)); break;
            case kHud: keep(picture.set_hud(!picture.hud)); break;
            case kVolDown: keep(picture.set_volume(picture.volume - 10)); break;
            case kVolUp: keep(picture.set_volume(picture.volume + 10)); break;
            case kExportShaders: ask_shaders(); break;
            case kPadBack: pad_menu(-1); break;
            case kPadNext: pad_menu(1); break;
            case kAbout: panel = Panel::About; focus = kClosePanel; break;
            case kHost: if (game.running()) game.stop(); else play("host", false); break;
            case kJoin: play("join", false); break;
            case kOpenLog: if (!open_in_os(game.log())) say("The log is " + game.log().u8string(), true); break;
            case kClosePanel: focus = panel == Panel::About ? kAbout : panel == Panel::Find ? kFind : panel == Panel::Pack ? (pack_is_movies ? kMovies : kTextures) : kPlay; panel = Panel::None; break;
            default: break;
        }
    }
    void event(const SDL_Event& e) {
        switch (e.type) {
            case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED: if (win) quit = true; break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED: if (!game.running()) picture.read(); break;
            case SDL_EVENT_MOUSE_MOTION: mx = e.motion.x / ui; my = e.motion.y / ui; show_focus = false; break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN: if (e.button.button == SDL_BUTTON_LEFT) { mx = e.button.x / ui; my = e.button.y / ui; mouse_down = true; } break;
            case SDL_EVENT_MOUSE_BUTTON_UP: if (e.button.button == SDL_BUTTON_LEFT) {
                mx = e.button.x / ui; my = e.button.y / ui; mouse_down = false;
                int id = kNone;
                for (const Hit& h : hits) if (h.rc.contains(mx, my)) id = h.id;
                press(id);
            } break;
            case SDL_EVENT_MOUSE_WHEEL:
                if (panel == Panel::Find && !search.running()) found_top = std::clamp(found_top + (e.wheel.y < 0.f ? 1 : e.wheel.y > 0.f ? -1 : 0), 0, std::max(0, search.count() - found_vis));
                if (several && games.size() > game_vis && panel == Panel::None && game_bar_rc.contains(mx, my)) {
                    const float d = e.wheel.x != 0.f ? e.wheel.x : -e.wheel.y;
                    if (d > 0.f && game_scroll + game_vis < games.size()) ++game_scroll;
                    else if (d < 0.f && game_scroll > 0) --game_scroll;
                }
                break;
            case SDL_EVENT_DROP_FILE: if (e.drop.data && panel == Panel::None && !game.running() && !import.running()) { drop_path = e.drop.data; dropped = true; take_disc(drop_path); if (!import.running()) dropped = false; } break;
            case SDL_EVENT_TEXT_INPUT: type(e.text.text); break;
            case SDL_EVENT_KEY_DOWN: {
                const SDL_Keycode k = e.key.key;
                if (editing) {
                    if (k == SDLK_BACKSPACE && !edited().empty()) {
                        while (!edited().empty() && (static_cast<unsigned char>(edited().back()) & 0xC0) == 0x80) edited().pop_back();
                        if (!edited().empty()) edited().pop_back();
                    }
                    else if (k == SDLK_RETURN || k == SDLK_ESCAPE || k == SDLK_TAB) edit(kNone);
                    else if (k == SDLK_V && (e.key.mod & SDL_KMOD_CTRL)) {
                        char* clip = SDL_GetClipboardText();
                        type(clip ? clip : "");
                        SDL_free(clip);
                    }
                    break;
                }
                if (k == SDLK_LEFT) move(-1, 0);
                else if (k == SDLK_RIGHT) move(1, 0);
                else if (k == SDLK_UP) move(0, -1);
                else if (k == SDLK_DOWN) move(0, 1);
                else if ((k == SDLK_RETURN || k == SDLK_SPACE || k == SDLK_KP_ENTER) && !e.key.repeat) press_focus();
                else if (k == SDLK_TAB && panel == Panel::None) go_tab(int(tab) + ((e.key.mod & SDL_KMOD_SHIFT) ? -1 : 1));
                else if (k == SDLK_ESCAPE) back();
            } break;
            case SDL_EVENT_GAMEPAD_ADDED: add_pad(e.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                for (size_t i = 0; i < pads.size(); ++i) if (SDL_GetGamepadID(pads[i]) == e.gdevice.which) { SDL_CloseGamepad(pads[i]); pads.erase(pads.begin() + long(i)); break; }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                switch (e.gbutton.button) {
                    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: move(-1, 0); break;
                    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: move(1, 0); break;
                    case SDL_GAMEPAD_BUTTON_DPAD_UP: move(0, -1); break;
                    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move(0, 1); break;
                    case SDL_GAMEPAD_BUTTON_SOUTH: press_focus(); break;
                    case SDL_GAMEPAD_BUTTON_START: if (panel == Panel::None && !game.running()) press(kPlay); break;
                    case SDL_GAMEPAD_BUTTON_EAST: back(); break;
                    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: if (panel == Panel::None) go_tab(int(tab) - 1); break;
                    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: if (panel == Panel::None) go_tab(int(tab) + 1); break;
                    default: break;
                }
                break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX || e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
                    const bool x = e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX;
                    int& held = x ? stick_x : stick_y;
                    const int now = e.gaxis.value > 18000 ? 1 : e.gaxis.value < -18000 ? -1 : std::abs(int(e.gaxis.value)) < 9000 ? 0 : held;
                    if (now != held) { held = now; if (now) move(x ? float(now) : 0.f, x ? 0.f : float(now)); }
                }
                break;
            default: break;
        }
    }
    int stick_x = 0, stick_y = 0;
    void press_focus() {                                            // the first press only shows where it is
        for (const Hit& h : hits) if (h.id == focus) { show_focus = true; press(focus); return; }
        if (!hits.empty()) { focus = hits.front().id; show_focus = true; }
    }

    // ---- drawing
    enum Look { Plain, Mint, Gold, Chosen };
    void button(Rect rc, const std::string& label, int id, Look look = Plain, bool on = true) {
        const bool hov = on && rc.contains(mx, my), focused = on && show_focus && focus == id;
        const Rect d{rc.x, rc.y + (hov && mouse_down ? 1.5f : 0.f), rc.w, rc.h};
        const FontAtlas& font = id >= kScale1 && id <= kScale6 ? fonts.small_b : look == Plain ? fonts.body : fonts.body_b;
        if (look == Plain || !on) {
            fill_rrect(ren, d, 10.f, hov ? rgba(30, 44, 90, 235) : rgba(20, 30, 64, 215), hov ? rgba(22, 34, 72, 235) : rgba(15, 22, 48, 215));
            stroke_rrect(ren, d, 10.f, 1.0f, hov ? with_a(kGold, 0.65f) : with_a(kTrack, 0.95f));
        } else {
            const Color top = look == Gold ? (hov ? rgba(255, 224, 162) : kGold) : (hov ? rgba(146, 246, 232) : kMint), bottom = look == Gold ? rgba(206, 152, 76) : kTeal;
            fill_rrect(ren, d, 10.f, top, bottom);
            stroke_rrect(ren, d, 10.f, 1.2f, with_a(kIvory, 0.70f));
        }
        if (focused) stroke_rrect(ren, {d.x - 3.f, d.y - 3.f, d.w + 6.f, d.h + 6.f}, 13.f, 2.4f, kIvory);
        const std::string text = font.fit(label, d.w - 14.f);
        font.draw(ren, d.x + (d.w - font.measure(text)) * 0.5f, d.y + (d.h - font.px) * 0.5f - 1.f, text, !on ? kText3 : look == Plain ? (hov ? kIvory : kText) : kNight0);
        if (on) hits.push_back({rc, id});
    }
    void ring(Rect rc, int id) { if (show_focus && focus == id) stroke_rrect(ren, {rc.x - 3.f, rc.y - 3.f, rc.w + 6.f, rc.h + 6.f}, 13.f, 2.4f, kIvory); }
    void toggle(float x, float& y, float w, const char* title, const char* sub, bool val, int id) {
        const Rect row{x, y, w, 50.f};
        const bool hov = row.contains(mx, my);
        fill_rrect(ren, row, 10.f, hov ? rgba(24, 35, 74, 220) : rgba(14, 20, 46, 200), rgba(11, 16, 38, 220));
        stroke_rrect(ren, row, 10.f, 1.0f, hov ? with_a(kGold, 0.50f) : with_a(kTrack, 0.75f));
        ring(row, id);
        fonts.body_b.draw(ren, x + 14.f, y + 8.f, title, kText);
        fonts.small.draw(ren, x + 14.f, y + 28.f, fonts.small.fit(sub, w - 84.f), kText3);
        const Rect pill{x + w - 58.f, y + 13.f, 44.f, 24.f};
        fill_rrect(ren, pill, 12.f, val ? kTeal : kTrack, val ? kMint : rgba(32, 40, 66));
        draw_circle_filled(ren, val ? pill.x + pill.w - 13.f : pill.x + 13.f, pill.y + 12.f, 9.f, kIvory, kIvory, 20);
        hits.push_back({row, id});
        y += 58.f;
    }
    void box(Rect rc, const std::string& text, const std::string& empty, int id) {
        fill_rrect(ren, rc, 10.f, rgba(9, 14, 34, 235), rgba(7, 11, 26, 235));
        stroke_rrect(ren, rc, 10.f, 1.3f, editing == id ? kMint : with_a(kGold, 0.45f));
        ring(rc, id);
        const bool hint = text.empty() && editing != id;
        fonts.body.draw(ren, rc.x + 12.f, rc.y + (rc.h - fonts.body.px) * 0.5f - 1.f, fonts.body.fit(hint ? empty : text + (editing == id ? "_" : ""), rc.w - 24.f), hint ? kText3 : kIvory);
        hits.push_back({rc, id});
    }
    // Text in lines of at most w. Returns where the next line would be.
    float paragraph(const FontAtlas& font, float x, float y, float w, const std::string& text, Color col, float step) {
        std::istringstream in(text);
        std::string line, word;
        while (in >> word) {
            if (!line.empty() && font.measure(line + " " + word) > w) { font.draw(ren, x, y, line, col); y += step; line.clear(); }
            line += (line.empty() ? "" : " ") + word;
            if (font.measure(line) > w) { font.draw(ren, x, y, font.fit(line, w), col); y += step; line.clear(); }
        }
        if (!line.empty()) { font.draw(ren, x, y, line, col); y += step; }
        return y;
    }

    void draw_stage(float x, float w, float H, float pad, float t) {
        draw_pill(ren, fonts.small_b, x, pad, "GAMECUBE  /  " + meta().id + "  /  NATIVE RECOMP", rgba(16, 25, 58, 210), with_a(kGold, 0.45f), kGold, true, art.primary);
        const float cards_h = several ? 60.f : 0.f;
        game_bar_rc = {};
        if (several) {
            const float row_w = std::min(w, 540.f), between = 10.f, row_y = pad + 40.f, card_h = 48.f;
            game_bar_rc = {x, row_y, row_w, card_h};
            const bool need_scroll = games.size() > 3 && (row_w - between * float(games.size() - 1)) / float(games.size()) < 136.f;
            const float arrow_w = need_scroll ? 30.f : 0.f, arrow_gap = need_scroll ? 8.f : 0.f;
            const float inner_x = x + arrow_w + arrow_gap;
            const float inner_w = row_w - 2.f * (arrow_w + arrow_gap);
            const size_t vis = need_scroll ? std::max<size_t>(1, std::min(games.size(), size_t((inner_w + between) / (136.f + between)))) : games.size();
            game_vis = vis;
            if (game_scroll + vis > games.size()) game_scroll = games.size() - vis;
            if (need_scroll) {
                button({x, row_y + 4.f, arrow_w, card_h - 8.f}, "<", kGamePrev, Plain, game_scroll > 0);
                button({x + row_w - arrow_w, row_y + 4.f, arrow_w, card_h - 8.f}, ">", kGameNext, Plain, game_scroll + vis < games.size());
            }
            const float card_w = (inner_w - between * float(vis - 1)) / float(vis);
            auto draw_card_title = [&](Rect c, const std::string& raw, Color col) {
                const float max_tw = c.w - 16.f;
                if (fonts.body_b.measure(raw) <= max_tw) {
                    fonts.body_b.draw(ren, c.x + (c.w - fonts.body_b.measure(raw)) * 0.5f, c.y + (c.h - fonts.body_b.px) * 0.5f - 1.f, raw, col);
                    return;
                }
                // Try wrapping onto two balanced lines in small_b before truncating.
                std::istringstream in(raw);
                std::string l1, l2, word;
                while (in >> word) {
                    if (l2.empty() && (l1.empty() || fonts.small_b.measure(l1 + " " + word) <= max_tw)) l1 += (l1.empty() ? "" : " ") + word;
                    else l2 += (l2.empty() ? "" : " ") + word;
                }
                if (!l2.empty()) {
                    l1 = fonts.small_b.fit(l1, max_tw);
                    l2 = fonts.small_b.fit(l2, max_tw);
                    const float sy = c.y + (c.h - fonts.small_b.px * 2.f - 4.f) * 0.5f;
                    fonts.small_b.draw(ren, c.x + (c.w - fonts.small_b.measure(l1)) * 0.5f, sy, l1, col);
                    fonts.small_b.draw(ren, c.x + (c.w - fonts.small_b.measure(l2)) * 0.5f, sy + fonts.small_b.px + 4.f, l2, col);
                } else {
                    const std::string one = fonts.small_b.fit(raw, max_tw);
                    fonts.small_b.draw(ren, c.x + (c.w - fonts.small_b.measure(one)) * 0.5f, c.y + (c.h - fonts.small_b.px) * 0.5f - 1.f, one, col);
                }
            };
            for (size_t k = 0; k < vis; ++k) {
                const size_t i = game_scroll + k;
                const Rect c{inner_x + float(k) * (card_w + between), row_y, card_w, card_h};
                const bool on = i == cur, hov = c.contains(mx, my);
                const Color tint = derive_game_theme(games[i].id, games[i].title).primary;
                fill_rrect(ren, c, 11.f, with_a(tint, on ? 0.30f : hov ? 0.20f : 0.10f), rgba(9, 14, 34, 225));
                stroke_rrect(ren, c, 11.f, on ? 1.8f : 1.0f, with_a(tint, on ? 0.95f : hov ? 0.65f : 0.35f));
                ring(c, kGameFirst + int(i));
                draw_card_title(c, names[i], on ? kIvory : kText2);
                hits.push_back({c, kGameFirst + int(i)});
            }
        }
        const float plate_y = pad + 56.f + cards_h, plate_w = std::min(w, 540.f), plate_h = std::clamp(H * 0.43f, 224.f, 286.f);
        draw_vector_wordmark_plate(ren, fonts, {x, plate_y, plate_w, plate_h}, meta().id, meta().title, art, t);
        const float story_y = plate_y + plate_h + 74.f;
        if (story_y + 22.f < H - pad - 88.f)
            fonts.small.draw(ren, x, story_y, fonts.small.fit(!core_ok() ? "This program is damaged: the game's core is missing. Download it again." : disc.valid ? "Ready  ·  " + meta().title + " (" + disc.region + ")" : std::string("Bring your own disc: ") + kFormats, plate_w), kText2);
        const float status_y = H - pad - 68.f;
        if (importing()) draw_pill(ren, fonts.small_b, x, status_y, import.kind == Import::Disc ? "Unpacking it once  ·  The plain disc takes up to 1.5 GB" : "Unpacking the HD pack once", rgba(14, 42, 46, 220), with_a(kMint, 0.65f), kMint, true, kMint);
        else if (disc.valid) draw_pill(ren, fonts.small_b, x, status_y, "Disc checked  ·  " + disc.game_id + " (" + disc.region + ")", rgba(14, 42, 46, 220), with_a(kMint, 0.65f), kMint, true, kMint);
        else if (!disc.error.empty()) draw_pill(ren, fonts.small_b, x, status_y, fonts.small_b.fit(disc.error, w - 28.f), rgba(58, 22, 26, 220), with_a(kCoral, 0.72f), kCoral, true, kCoral);
        else draw_pill(ren, fonts.small_b, x, status_y, "No disc yet", rgba(34, 28, 18, 220), with_a(kGold, 0.55f), kGold, true, kGold);
        fonts.small.draw(ren, x, H - pad - 20.f, fonts.small.fit("The Nimbus Recompilation Project  ·  Kami " + meta().kami + "  ·  Eye of Providence " + meta().eop, w), kText3);
    }

    void draw_play(float x, float y, float w, float bottom) {
        if (importing()) {
            const Rect bar{x, y, w, 54.f};
            const float part = float(import.percent()) / 100.f;
            fill_rrect(ren, bar, 12.f, rgba(14, 20, 46, 230), rgba(11, 16, 38, 230));
            if (part > 0.06f) fill_rrect(ren, {bar.x, bar.y, bar.w * part, bar.h}, 12.f, with_a(kMint, 0.42f), with_a(kTeal, 0.42f));
            stroke_rrect(ren, bar, 12.f, 1.2f, with_a(kMint, 0.60f));
            const std::string label = std::string(import.kind == Import::Disc ? "Unpacking the disc" : "Unpacking the HD pack") + "  ·  " + std::to_string(import.percent()) + "%";
            fonts.body_b.draw(ren, bar.x + (bar.w - fonts.body_b.measure(label)) * 0.5f, bar.y + (bar.h - fonts.body_b.px) * 0.5f - 1.f, label, kIvory);
            button({x, y + 68.f, w, 40.f}, "Stop", kStopImport);
        } else if (disc.valid) {
            const float two = std::max(116.f, w * 0.34f);
            button({x, y, w - two - 8.f, 54.f}, "PLAY", kPlay, Mint, ready());
            button({x + w - two, y, two, 54.f}, "2 PLAYERS", kTwo, Plain, ready());
            button({x, y + 68.f, w, 40.f}, "Change disc...", kDisc);
        } else {
            button({x, y, w, 54.f}, "CHOOSE GAMECUBE DISC", kPlay, Gold);
            const Rect hint{x, y + 66.f, w, 46.f};
            fill_rrect(ren, hint, 10.f, rgba(22, 26, 48, 175), rgba(14, 18, 38, 185));
            stroke_rrect(ren, hint, 10.f, 1.0f, with_a(kGold, 0.28f));
            fonts.small.draw(ren, hint.x + 12.f, hint.y + 7.f, "ISO, GCM, NKit, RVZ, WIA, CISO, GCZ", kGold);
            fonts.small.draw(ren, hint.x + 12.f, hint.y + 25.f, "or a ZIP, 7z or RAR with it. You can drop it here.", kText3);
        }
        y += 120.f;
        const float half = (w - 8.f) / 2.f;
        const bool free = !importing();
        button({x, y, half, 38.f}, textures.ok ? "HD textures: on" : "HD textures...", kTextures, Plain, free);
        button({x + half + 8.f, y, half, 38.f}, movies.ok ? "HD movies: on" : "HD movies...", kMovies, Plain, free);
        button({x, y + 48.f, half, 38.f}, "Find my files", kFind, Plain, free);
        button({x + half + 8.f, y + 48.f, half, 38.f}, "Saves and states", kFolder);
        y += 98.f;
        const Rect spec{x, y, w, std::max(60.f, std::min(206.f, bottom - y))};
        fill_rrect(ren, spec, 12.f, rgba(9, 14, 34, 200), rgba(8, 12, 28, 220));
        stroke_rrect(ren, spec, 12.f, 1.0f, with_a(kTrack, 0.75f));
        float sy = spec.y + 12.f;
        auto row = [&](const char* k, const std::string& v, Color c) {
            if (sy + 18.f > spec.y + spec.h) return;
            fonts.small.draw(ren, spec.x + 14.f, sy, k, kText3);
            const std::string f = fonts.small_b.fit(v, spec.w - 116.f);
            fonts.small_b.draw(ren, spec.x + spec.w - 14.f - fonts.small_b.measure(f), sy, f, c);
            sy += 24.f;
        };
        auto pack = [&](const char* k, const PackCheck& c) { row(k, c.ok ? c.text : c.text.empty() ? "None" : c.text, c.ok ? kMint : c.text.empty() ? kText3 : kCoral); };
        row("Disc", disc.valid ? fs::u8path(disc.path).filename().u8string() : "None", disc.valid ? kText : kText3);
        row("Resolution", kSizes[picture.scale - 1], kText);
        pack("HD textures", textures);
        pack("HD movies", movies);
        row("Core", core_ok() ? (meta().core_sha256.empty() ? "Included" : meta().core_sha256.substr(0, 12)) : "Missing", core_ok() ? kMint : kCoral);
        row("Graphics", "Eye of Providence " + meta().eop, kText2);
        row("Version", meta().version, kText2);
        row("Game", meta().id, kText2);
    }

    void draw_display(float x, float y, float w) {
        fonts.small_b.draw(ren, x, y, "RESOLUTION", kGold);
        const std::string size = picture.scale == 6 ? "4K" : picture.scale == 1 ? "as on the console" : "";
        fonts.small_b.draw(ren, x + w - fonts.small_b.measure(size), y, size, kMint);
        y += 22.f;
        const float bw = (w - 12.f) / 3.f;
        for (int i = 0; i < 6; ++i) button({x + float(i % 3) * (bw + 6.f), y + float(i / 3) * 42.f, bw, 36.f}, std::to_string(i + 1) + "x  " + kSizes[i], kScale1 + i, picture.scale == i + 1 ? Mint : Plain);
        y += 94.f;
        toggle(x, y, w, "Full screen", "The game starts in full screen (F11)", picture.fullscreen, kFullscreen);
        toggle(x, y, w, "Vertical sync", "No tearing, a little more delay", picture.vsync, kVsync);
        toggle(x, y, w, "Performance display", "FPS, speed and load in the game (F3)", picture.hud, kHud);
        fonts.small_b.draw(ren, x, y + 4.f, "VOLUME", kGold);
        const std::string v = std::to_string(picture.volume) + "%";
        fonts.small_b.draw(ren, x + w - fonts.small_b.measure(v), y + 4.f, v, kMint);
        y += 26.f;
        button({x, y, 44.f, 34.f}, "-", kVolDown);
        button({x + w - 44.f, y, 44.f, 34.f}, "+", kVolUp);
        const Rect bar{x + 56.f, y + 13.f, w - 112.f, 8.f};
        fill_rrect(ren, bar, 4.f, kTrack, kTrack);
        if (picture.volume > 0) fill_rrect(ren, {bar.x, bar.y, bar.w * (float(picture.volume) / 100.f), bar.h}, 4.f, kTeal, kMint);
        y += 52.f;
        fonts.small_b.draw(ren, x, y, "CAPTURED SHADERS", kGold);
        y += 22.f;
        button({x, y, w, 38.f}, "Export captured shaders...", kExportShaders, Plain, !game.running());
    }

    void draw_controls(float x, float y, float w, float bottom) {
        fonts.small_b.draw(ren, x, y, "CONTROLLER BUTTON FOR THE GAME MENU", kGold);
        y += 20.f;
        button({x, y, 40.f, 36.f}, "<", kPadBack);
        button({x + w - 40.f, y, 40.f, 36.f}, ">", kPadNext);
        std::string now = "Custom: " + picture.pad_menu;
        for (const auto& m : kPadMenus) if (picture.pad_menu == m.first) now = m.second;
        now = fonts.body_b.fit(now, w - 96.f);
        fonts.body_b.draw(ren, x + (w - fonts.body_b.measure(now)) * 0.5f, y + 9.f, now, kIvory);
        y += 48.f;
        fonts.small_b.draw(ren, x, y, "KEYBOARD", kGold);
        fonts.small_b.draw(ren, x + w * 0.42f, y, "GAMECUBE", kGold);
        y += 19.f;
        const float step = std::min(20.f, (bottom - 44.f - y) / float(std::size(kKeys)));
        for (const auto& k : kKeys) {
            fonts.small.draw(ren, x, y, k.first, kText2);
            fonts.small.draw(ren, x + w * 0.42f, y, fonts.small.fit(k.second, w * 0.58f), kText);
            y += step;
        }
        button({x, bottom - 34.f, w, 34.f}, "About and licenses", kAbout);
    }

    void draw_lan(float x, float y, float w, float bottom) {
        const bool on = game.running();
        fonts.small_b.draw(ren, x, y, "YOUR NAME", kText2);
        y += 20.f;
        box({x, y, w, 36.f}, lan_name, device_name(), kNameBox);
        y += 50.f;
        button({x, y, w, 46.f}, on ? (game.lan == "host" ? "STOP LAN GAME" : "STOP LOOKING") : "HOST ON LAN", kHost, on ? Gold : Mint, on || ready());
        y += 62.f;
        fonts.small_b.draw(ren, x, y, "HOST ADDRESS", kText2);
        y += 20.f;
        box({x, y, w, 36.f}, lan_host, "Empty: finds it by itself", kHostBox);
        y += 46.f;
        button({x, y, w, 42.f}, "JOIN ON LAN", kJoin, Plain, !on && ready());
        y += 56.f;
        if (bottom - y < 40.f) return;
        const Rect note{x, y, w, std::min(118.f, bottom - y)};
        fill_rrect(ren, note, 12.f, rgba(9, 14, 34, 195), rgba(8, 12, 28, 215));
        stroke_rrect(ren, note, 12.f, 1.0f, with_a(kTrack, 0.75f));
        paragraph(fonts.small, x + 14.f, y + 10.f, w - 28.f, on && game.lan == "host" ? "Waiting. The other player opens the same version of this program and chooses JOIN ON LAN. PC and phone can play together."
            : "Both players need the same version of this program and the same disc. The host is player 1; the other plays on a copy of the host's memory card.", kText2, 18.f);
    }

    static std::string size_text(uint64_t n) {
        char t[32];
        if (n >= 1ull << 30) std::snprintf(t, sizeof t, "%.1f GB", double(n) / double(1ull << 30)); else std::snprintf(t, sizeof t, "%d MB", int(std::max<uint64_t>(1, n >> 20)));
        return t;
    }
    // The end of a path says more than its beginning.
    std::string path_end(const FontAtlas& font, std::string p, float w) const {
        if (font.measure(p) <= w) return p;
        while (!p.empty() && font.measure("..." + p) > w) { p.erase(0, 1); while (!p.empty() && (static_cast<unsigned char>(p[0]) & 0xC0) == 0x80) p.erase(0, 1); }
        return "..." + p;
    }
    void draw_find(float W, float H) {
        const float w = std::min(860.f, W - 60.f), h = H - 60.f, x = (W - w) / 2, y = 30.f, in = x + 26.f, iw = w - 52.f, by = y + h - 58.f;
        fill_rrect(ren, {x, y, w, h}, 18.f, rgba(17, 25, 56, 255), rgba(9, 14, 34, 255));
        stroke_rrect(ren, {x, y, w, h}, 18.f, 1.4f, with_a(kGold, 0.60f));
        fonts.h2.draw(ren, in, y + 20.f, "Find my files", kIvory);
        const bool looking = search.running(), taking = import.running() || !wanted.empty();
        float ty = y + 56.f;
        if (looking || taking) {
            const float part = float(looking ? search.percent() : import.percent()) / 100.f;
            const Rect bar{in, ty + 6.f, iw, 16.f};
            fill_rrect(ren, bar, 8.f, kTrack, kTrack);
            if (part > 0.02f) fill_rrect(ren, {bar.x, bar.y, bar.w * part, bar.h}, 8.f, kTeal, kMint);
            ty += 36.f;
            const std::string what = looking ? "Looking in " + search.note() : wanted.empty() ? "" : "Taking in " + std::to_string(found_all - int(wanted.size()) + 1) + " of " + std::to_string(found_all) + ": " + search.item(wanted.front()).path;
            fonts.body.draw(ren, in, ty, path_end(fonts.body, what, iw), kText);
            if (looking && search.count()) fonts.body.draw(ren, in, ty + 26.f, std::to_string(search.count()) + " found so far", kMint);
            button({in, by, iw, 40.f}, looking ? "Stop and show what was found" : "Stop", kFindStop);
            return;
        }
        const int n = search.count();
        if (found_look) { look_at_found(); if (focus == kFindStop) focus = news.empty() ? kClosePanel : kFindAll; }
        const std::string head = !found_note.empty() ? found_note : !n ? "Nothing found: no disc and no HD pack of this program in your files." : std::to_string(n) + " found, " + std::to_string(news.size()) + " new. Choose one, or take in everything new.";
        ty = paragraph(fonts.body, in, ty, iw, head, found_note.empty() || found_good == found_all ? kText2 : kCoral, 20.f) + 6.f;
        const float row_h = 50.f;
        found_vis = std::max(1, int((by - 10.f - ty) / row_h));
        found_top = std::clamp(found_top, 0, std::max(0, n - found_vis));
        for (int i = found_top; i < n && i < found_top + found_vis; ++i, ty += row_h) {
            const TnrpFound& f = search.item(i);
            const Rect r{in, ty, iw, row_h - 6.f};
            const bool hov = r.contains(mx, my), is_new = std::find(news.begin(), news.end(), i) != news.end();
            fill_rrect(ren, r, 10.f, hov ? rgba(24, 35, 74, 235) : rgba(14, 20, 46, 220), rgba(11, 16, 38, 230));
            stroke_rrect(ren, r, 10.f, 1.f, hov ? with_a(kGold, 0.55f) : with_a(kTrack, 0.8f));
            ring(r, kFoundFirst + i);
            const std::string tag = is_new ? "BEST" : have[size_t(i)] ? "LINKED" : "";
            const std::string info = size_text(f.size) + (f.kind == TNRP_AS_IS ? "  ·  used where it lies" : f.kind == TNRP_IN_FOLDER ? "  ·  folder" : "  ·  is unpacked");
            const float tw = fonts.small_b.measure(tag), info_w = fonts.small.measure(info);
            fonts.small_b.draw(ren, r.x + r.w - 12.f - tw, r.y + 6.f, tag, is_new ? kGold : kText3);
            fonts.body_b.draw(ren, r.x + 12.f, r.y + 5.f, fonts.body_b.fit(games[size_t(f.game)].title + (f.what == TNRP_DISC ? "  ·  Disc" : f.what == TNRP_TEXTURES ? "  ·  HD textures" : "  ·  HD movies"), r.w - 40.f - tw), kIvory);
            fonts.small.draw(ren, r.x + r.w - 12.f - info_w, r.y + 26.f, info, kText2);
            fonts.small.draw(ren, r.x + 12.f, r.y + 26.f, path_end(fonts.small, f.path, r.w - 40.f - info_w), kText3);
            hits.push_back({r, kFoundFirst + i});
        }
        const float third = (iw - 20.f) / 3.f;
        button({in, by, third, 40.f}, "Take in all new (" + std::to_string(news.size()) + ")", kFindAll, Mint, !news.empty());
        button({in + third + 10.f, by, third, 40.f}, "Search again", kFindAgain);
        button({in + (third + 10.f) * 2.f, by, third, 40.f}, "Close", kClosePanel);
    }

    void draw_panel(float W, float H) {
        SDL_FRect all{0, 0, W, H};
        SDL_SetRenderDrawColor(ren, 3, 5, 16, 190);
        SDL_RenderFillRect(ren, &all);
        hits.clear();
        if (panel == Panel::Find) { draw_find(W, H); return; }
        const float w = std::min(620.f, W - 80.f), h = panel == Panel::Pack ? 216.f : 300.f, x = (W - w) / 2, y = (H - h) / 2, in = x + 26.f, iw = w - 52.f;
        fill_rrect(ren, {x, y, w, h}, 18.f, rgba(17, 25, 56, 255), rgba(9, 14, 34, 255));
        stroke_rrect(ren, {x, y, w, h}, 18.f, 1.4f, with_a(panel == Panel::Ended ? kCoral : kGold, 0.60f));
        const float by = y + h - 60.f;
        if (panel == Panel::About) {
            fonts.h2.draw(ren, in, y + 22.f, fonts.h2.fit(several ? program.title : meta().title, iw), kIvory);
            float ty = y + 62.f;
            ty = paragraph(fonts.body, in, ty, iw, "A native recompilation by The Nimbus Recompilation Project, version " + meta().version + ". It runs on Kami-No-Shinden " + meta().kami + " and Eye of Providence " + meta().eop + ".", kText, 21.f) + 8.f;
            ty = paragraph(fonts.body, in, ty, iw, "No game data is included. You use your own disc.", kText, 21.f) + 8.f;
            paragraph(fonts.small, in, ty, iw, "Free software under the GNU GPL, version 3. The licenses of everything in it are in the program's LICENSES folder.", kText2, 18.f);
            button({in, by, iw, 40.f}, "Close", kClosePanel, Mint);
        } else if (panel == Panel::Ended) {
            fonts.h2.draw(ren, in, y + 22.f, game.headline, kIvory);
            float ty = y + 62.f;
            for (const auto& l : game.details) if (ty < by - 40.f) ty = paragraph(fonts.body, in, ty, iw, l, kText, 20.f) + 4.f;
            fonts.small.draw(ren, in, by - 24.f, fonts.small.fit("Your saves are kept. The log has the whole story.", iw), kText3);
            button({in, by, iw * 0.5f - 5.f, 40.f}, "Open the log", kOpenLog);
            button({in + iw * 0.5f + 5.f, by, iw * 0.5f - 5.f, 40.f}, "Close", kClosePanel, Mint);
        } else {
            const PackCheck& c = pack_is_movies ? movies : textures;
            fonts.h2.draw(ren, in, y + 22.f, pack_is_movies ? "HD movies" : "HD textures", kIvory);
            fonts.body.draw(ren, in, y + 58.f, fonts.body.fit(c.ok ? "Linked: " + c.text : "Choose the pack for " + meta().title + ".", iw), kText2);
            const float half = (iw - 10.f) / 2.f;
            button({in, y + 92.f, half, 42.f}, "ZIP, 7z or RAR...", kPackFile, Mint);
            button({in + half + 10.f, y + 92.f, half, 42.f}, "Folder...", kPackFolder);
            if (!own.text(pack_is_movies ? "hd_movies" : "hd_pack").empty()) {
                button({in, by, half, 40.f}, "Remove", kPackRemove);
                button({in + half + 10.f, by, half, 40.f}, "Cancel", kClosePanel);
            } else button({in, by, iw, 40.f}, "Cancel", kClosePanel);
        }
    }

    void draw(float t) {
        int ow = 1120, oh = 660, ww = 1120, wh = 660;
        SDL_GetCurrentRenderOutputSize(ren, &ow, &oh);
        SDL_GetWindowSize(win, &ww, &wh);
        const float was = bake;
        fit_scale();
        if (std::fabs(bake - was) > 0.01f) { fonts.destroy(); fonts.init(ren, bake); }      // another screen, or another size
        SDL_SetRenderScale(ren, ww > 0 ? float(ow) / float(ww) * ui : ui, wh > 0 ? float(oh) / float(wh) * ui : ui);
        const float W = float(ww) / ui, H = float(wh) / ui, pad = H < 600.f ? 26.f : 38.f, gap = 30.f;
        const float right_w = std::clamp(W * 0.39f, 350.f, 440.f), left_w = W - pad * 2.f - gap - right_w, right_x = pad + left_w + gap;
        hits.clear();
        draw_observatory_backdrop(ren, W, H, meta().id, art.primary, t);
        const Rect card{right_x, pad, right_w, H - pad * 2.f};
        fill_rrect(ren, {card.x + 2, card.y + 6, card.w, card.h}, 18.f, rgba(2, 4, 14, 140), rgba(2, 4, 14, 180));
        fill_rrect(ren, card, 18.f, kCardBg, rgba(9, 14, 34, 238));
        stroke_rrect(ren, card, 18.f, 1.25f, with_a(kGold, 0.42f));
        const float crown = (card.w - 96.f) * 0.5f;
        fill_grad_h(ren, {card.x + 48.f, card.y + 1.f, crown, 1.5f}, with_a(kGold, 0.0f), with_a(kGold, 0.55f));
        fill_grad_h(ren, {card.x + 48.f + crown, card.y + 1.f, crown, 1.5f}, with_a(kGold, 0.55f), with_a(kGold, 0.0f));
        const float x = card.x + 22.f, w = card.w - 44.f, bottom = card.y + card.h - 44.f;
        float y = card.y + 18.f;
        const float tab_h = 34.f, tab_w = (w - 10.f) / float(kTabs);
        fill_rrect(ren, {x, y, w, tab_h}, 10.f, rgba(8, 12, 30, 210), rgba(8, 12, 30, 210));
        stroke_rrect(ren, {x, y, w, tab_h}, 10.f, 1.0f, with_a(kTrack, 0.9f));
        const char* tabs[kTabs] = {"Play", "Display", "Controls", "LAN"};
        for (int i = 0; i < kTabs; ++i) {
            const Rect r{x + 2.f + float(i) * (tab_w + 2.f), y + 2.f, tab_w, tab_h - 4.f};
            const bool on = int(tab) == i, hov = r.contains(mx, my);
            if (on) { fill_rrect(ren, r, 8.f, rgba(30, 44, 92, 240), rgba(20, 31, 68, 240)); stroke_rrect(ren, r, 8.f, 1.0f, with_a(kGold, 0.60f)); }
            else if (hov) fill_rrect(ren, r, 8.f, rgba(22, 32, 68, 140), rgba(22, 32, 68, 140));
            ring(r, kTabFirst + i);
            fonts.small_b.draw(ren, r.x + (r.w - fonts.small_b.measure(tabs[i])) * 0.5f, r.y + (r.h - fonts.small_b.px) * 0.5f - 1.f, tabs[i], on ? kIvory : kText2);
            hits.push_back({r, kTabFirst + i});
        }
        y += tab_h + 18.f;
        if (tab == Tab::Play) draw_play(x, y, w, bottom);
        else if (tab == Tab::Display) draw_display(x, y, w);
        else if (tab == Tab::Controls) draw_controls(x, y, w, bottom);
        else draw_lan(x, y, w, bottom);
        fonts.small.draw(ren, x, card.y + card.h - 31.f, fonts.small.fit(!status.empty() ? status : pads.empty() ? "Arrow keys and Enter work too" : "A chooses  ·  B goes back  ·  L and R change the page", w),
                         status.empty() ? kText3 : status_bad ? kCoral : kMint);
        draw_stage(pad, left_w, H, pad, t);
        if (panel != Panel::None) draw_panel(W, H);
        SDL_RenderPresent(ren);
    }
};

}  // namespace

int main(int argc, char** argv) {
    fs::path manifest, disc, screenshot;
    std::string tab, panel;
    bool check = false, where = false;
    fs::path extract;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--game-json" && i + 1 < argc) manifest = fs::u8path(argv[++i]);
        else if (a == "--disc" && i + 1 < argc) disc = fs::u8path(argv[++i]);
        else if (a == "--screenshot" && i + 1 < argc) screenshot = fs::u8path(argv[++i]);
        else if (a == "--tab" && i + 1 < argc) tab = argv[++i];
        else if (a == "--panel" && i + 1 < argc) panel = argv[++i];
        else if (a == "--check") check = true;
        else if (a == "--print-dir") where = true;
        else if (a == "--extract" && i + 1 < argc) extract = fs::absolute(fs::u8path(argv[++i]));
    }

    static App app;
    app.base = exe_dir();
    if (Bundle::here()) {                           // the one file a player downloads: the program is behind this launcher
        static Bundle bundle;
        std::string why;
        const bool quiet = check || where || !extract.empty();
        app.app_dir = bundle.unpacked(!quiet, extract, why);
        if (app.app_dir.empty()) {
            std::fprintf(stderr, "tnrp-launcher: %s\n", why.c_str());
            if (!quiet) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "This program can't start", why.c_str(), nullptr);
            return 1;
        }
        if (!extract.empty()) {
            std::error_code ec;
            const fs::path to = extract / "app";
            const bool there = fs::exists(to, ec);
            if (!there) fs::rename(app.app_dir, to, ec);
            const bool failed = there || ec;
            if (failed) fs::remove_all(app.app_dir, ec);
            fs::remove(extract / "unpacking.lock", ec);
            if (failed) { std::fprintf(stderr, "tnrp-launcher: %s is already there, or can't be written\n", to.u8string().c_str()); return 1; }
            app.app_dir = to;
        }
        if (where || !extract.empty()) { std::printf("%s\n", app.app_dir.u8string().c_str()); return 0; }
#if !defined(_WIN32)
        if (!check && screenshot.empty()) menu_entry(bundle.program(), app.app_dir / "launcher" / "icon.png");
#endif
        if (manifest.empty()) manifest = app.app_dir / "launcher" / "game.json";
    } else app.app_dir = resolve_app_dir(app.base);
    if (manifest.empty()) manifest = app.base / "game.json";
    if (!fs::is_regular_file(manifest)) manifest = app.app_dir / "launcher" / "game.json";
    if (!load_program(manifest, app.program, app.games)) {
        std::fprintf(stderr, "tnrp-launcher: %s is missing or damaged\n", manifest.u8string().c_str());
        if (!check) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "This program is damaged", "A part of it is missing (game.json). Please download it again.", nullptr);
        return 1;
    }
    for (auto& g : app.games) {
        if (!newer_cpu() && !g.core_base.empty()) { g.core = g.core_base; g.core_sha256.clear(); }
        probe_core_identity(app.app_dir, g);
    }

    if (check) {
#if defined(_WIN32)
        const char* parts[] = {"bin/kami-gc.exe", "eop/bin/libsagas_live_graphics.dll"};
#else
        const char* parts[] = {"bin/kami-gc", "eop/lib/libsagas_live_graphics.so"};
#endif
        std::vector<std::string> need(std::begin(parts), std::end(parts));
        for (const auto& g : app.games) {
            need.push_back(g.core);                 // a game without a core is a fault too
            for (const std::string* f : {&g.rel_images, &g.shader_seed}) if (!f->empty()) need.push_back(*f);
        }
        for (const auto& f : need) if (f.empty() || !fs::is_regular_file(app.app_dir / fs::u8path(f))) {
            std::fprintf(stderr, "CHECK FAIL: missing %s\n", f.empty() ? "a core" : f.c_str());
            return 2;
        }
        for (const auto& g : app.games) std::printf("OK: %s (%s) | core=%s | kami=%s | eop=%s\n", g.title.c_str(), g.id.c_str(), g.core.c_str(), g.kami.c_str(), g.eop.c_str());
        return 0;
    }

    app.several = app.games.size() > 1;
    app.names = short_titles(app.games);
    app.program_dir = default_work_dir(app.program.slug);
    app.session = app.program_dir / "eop-session";
    app.shared = Ini(app.program_dir / "program.ini");
    size_t first = 0;
    std::string last = app.shared.text("game");
    if (last.empty() && !app.games[0].saves_before.empty())     // the game an earlier release showed last
        last = json_get_string(file_text((data_home() / fs::u8path(app.games[0].saves_before)).parent_path().parent_path() / "launcher-settings.json"), "game");
    for (size_t i = 0; i < app.games.size(); ++i) if (app.games[i].id == last) first = i;
    app.show_game(first);
    app.lan_host = app.shared.text("lan_host");
    app.lan_name = app.shared.text("lan_name");
    app.picture = Picture(app.session);

    SDL_SetAppMetadata(app.program.title.c_str(), app.program.version.c_str(), ("tnrp-" + app.program.slug).c_str());
    SDL_SetHint(SDL_HINT_VIDEO_X11_NET_WM_BYPASS_COMPOSITOR, "0");
    SDL_SetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) { std::fprintf(stderr, "tnrp-launcher: %s\n", SDL_GetError()); return 1; }
    if (!app.open_window(!screenshot.empty())) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "The window can't be opened", SDL_GetError(), nullptr);
        return 1;
    }
    app.tab = tab == "display" ? Tab::Display : tab == "controls" ? Tab::Controls : tab == "lan" ? Tab::Lan : Tab::Play;
    app.panel = panel == "about" ? Panel::About : panel == "pack" ? Panel::Pack : Panel::None;
    if (panel == "find") app.find_files();
    if (!disc.empty()) app.take_disc(disc.u8string());

    const uint64_t start = SDL_GetTicks();
    int frames = 0;
    while (!app.quit) {
        std::string got_disc, got_pack, got_shaders, failed;
        {
            std::lock_guard<std::mutex> lk(g_picked.mu);
            got_disc.swap(g_picked.disc);
            got_pack.swap(g_picked.pack);
            got_shaders.swap(g_picked.shaders);
            failed.swap(g_picked.error);
        }
        if (!failed.empty()) app.say("The system's file window can't be opened (" + failed + "). Drop the file on this window.", true);
        if (!app.game.running() && !app.import.running()) {
            if (!got_disc.empty()) app.take_disc(got_disc);
            else if (!got_pack.empty()) app.take_pack(got_pack, app.pack_is_movies);
            else if (!got_shaders.empty()) app.export_shaders(got_shaders);
        }
        if (app.import.ended()) app.import_ended();
        for (SDL_Event e; SDL_PollEvent(&e);) app.event(e);
        if (app.game.running()) {
            if (app.game.ended()) app.game_ended();
            else {
                if (!app.game.lan.empty() && !app.game.met) { app.game.look(); if (app.game.met) app.step_back(); }
                if (app.game.lan.empty() || app.game.met) { SDL_Delay(50); continue; }     // the game has the screen
            }
        }
        app.draw(screenshot.empty() ? float(SDL_GetTicks() - start) * 0.001f : 1.8f);
        if (!screenshot.empty() && ++frames >= 2) {
            if (SDL_Surface* shot = SDL_RenderReadPixels(app.ren, nullptr)) { SDL_SaveBMP(shot, screenshot.u8string().c_str()); SDL_DestroySurface(shot); }
            break;
        }
    }
    if (app.editing) app.edit(kNone);
    app.import.stop();
    app.search.stop();
    app.step_back();
    return 0;
}
