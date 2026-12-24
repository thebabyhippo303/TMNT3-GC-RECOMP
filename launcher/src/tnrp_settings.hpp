// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The player's choices. Picture, sound and controller settings live in Eye of Providence's own files, which its F1 menu changes too: they are read
// from there, and only what was changed here is written back.

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace tnrp {

namespace fs = std::filesystem;

// A variable of the system as UTF-8, on Windows too.
inline std::string env(const char* name) {
    const char* v = SDL_GetEnvironmentVariable(SDL_GetEnvironment(), name);
    return v ? v : "";
}

// A file of "key=value" lines. Lines of others stay as they are.
class Ini {
    fs::path path_;
    std::vector<std::pair<std::string, std::string>> rows_;
public:
    Ini() = default;
    explicit Ini(fs::path path) : path_(std::move(path)) { load(); }
    void load() {
        rows_.clear();
        std::ifstream in(path_);
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t eq = line.find('=');
            if (eq != std::string::npos) rows_.emplace_back(line.substr(0, eq), line.substr(eq + 1));
        }
    }
    bool has(const std::string& key) const {
        return std::any_of(rows_.begin(), rows_.end(), [&](const auto& r) { return r.first == key; });
    }
    std::string text(const std::string& key, const std::string& def = "") const {
        for (const auto& r : rows_) if (r.first == key) return r.second;
        return def;
    }
    int number(const std::string& key, int def) const {
        const std::string v = text(key);
        char* end = nullptr;
        const long n = std::strtol(v.c_str(), &end, 10);
        return end != v.c_str() ? int(n) : def;
    }
    // Changes these keys in the file as it is now. False when it can't be written.
    bool set(std::initializer_list<std::pair<std::string, std::string>> changes) {
        load();
        for (const auto& c : changes) {
            auto at = std::find_if(rows_.begin(), rows_.end(), [&](const auto& r) { return r.first == c.first; });
            if (at != rows_.end()) at->second = c.second;
            else rows_.push_back(c);
        }
        std::error_code ec;
        fs::create_directories(path_.parent_path(), ec);
        fs::path part = path_;
        part += ".part";
        {
            std::ofstream out(part, std::ios::trunc);
            for (const auto& r : rows_) out << r.first << "=" << r.second << "\n";
            if (!out.flush()) return false;
        }
        fs::rename(part, path_, ec);
        return !ec;
    }
};

inline constexpr const char* kHudRows[] = {"fps", "speed", "maximum", "load", "frametime", "vi", "resolution"};

// Which button of a controller opens the game's menu: what the renderer calls it, and what people do.
inline constexpr std::pair<const char*, const char*> kPadMenus[] = {
    {"guide", "Guide / Home"}, {"back", "Back / View / Select"}, {"leftstick", "Left stick (L3)"},
    {"rightstick", "Right stick (R3)"}, {"misc1", "Share / Capture"}, {"none", "Back + Start only"}};

// The renderer's settings, for every game of the program.
class Picture {
    Ini settings_, hud_;
public:
    int scale = 2, volume = 100;
    bool fullscreen = false, vsync = false, hud = true;
    std::string pad_menu = "guide";

    Picture() = default;
    explicit Picture(const fs::path& session) : settings_(session / "user" / "settings.ini"), hud_(session / "user" / "performance.ini") {
        // The start for somebody who never set anything. What is there already stays.
        const std::pair<const char*, const char*> first[] = {{"scale", "2"}, {"fullscreen", "0"}, {"vsync", "0"}, {"audio_volume", "100"}, {"padkey:menu", "guide"}};
        for (const auto& f : first) if (!settings_.has(f.first)) settings_.set({{f.first, f.second}});
        bool any = false;
        for (const char* row : kHudRows) any |= hud_.has(row);
        if (!any) set_hud(true);
        read();
    }
    // The F1 menu may have changed them while the game ran.
    void read() {
        settings_.load();
        hud_.load();
        scale = std::clamp(settings_.number("scale", 2), 1, 6);
        volume = settings_.number("audio_mute", 0) ? 0 : std::clamp(settings_.number("audio_volume", 100), 0, 100);
        fullscreen = settings_.number("fullscreen", 0) != 0;
        vsync = settings_.number("vsync", 0) != 0;
        pad_menu = settings_.text("padkey:menu", "guide");
        hud = false;
        for (const char* row : kHudRows) hud |= hud_.number(row, 0) != 0;
    }
    bool set_scale(int v) { scale = v; return settings_.set({{"scale", std::to_string(v)}}); }
    bool set_volume(int v) { volume = std::clamp(v, 0, 100); return settings_.set({{"audio_volume", std::to_string(volume)}, {"audio_mute", "0"}}); }
    bool set_fullscreen(bool v) { fullscreen = v; return settings_.set({{"fullscreen", v ? "1" : "0"}}); }
    bool set_vsync(bool v) { vsync = v; return settings_.set({{"vsync", v ? "1" : "0"}}); }
    bool set_pad_menu(const std::string& v) { pad_menu = v; return settings_.set({{"padkey:menu", v}}); }
    bool set_hud(bool v) {
        hud = v;
        const std::string s = v ? "1" : "0";
        return hud_.set({{"fps", s}, {"speed", s}, {"maximum", s}, {"load", s}, {"frametime", s}, {"vi", s}, {"resolution", s}});
    }
};

}  // namespace tnrp
