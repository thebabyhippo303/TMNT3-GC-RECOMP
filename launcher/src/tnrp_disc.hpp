// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// What a program knows about its games (game.json), and what a disc is.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "tnrp_import.h"

namespace tnrp {

namespace fs = std::filesystem;

struct GameManifest {
    std::string console = "gc";
    std::string id = "GAME00";
    std::string title = "GameCube Title";
    std::string slug = "gamecube-title";
    std::string version = "0.1.0";
    std::string core;
    std::string core_base;      // a second core, for processors from before about 2013
    std::string saves_before;   // where an earlier release of this program kept this game's saves
    std::string core_sha256;
    std::string main_dol_sha256;
    int target_fps = 0;
    std::string idle;
    std::string rel_images;
    std::string shader_seed;
    std::string kami;
    std::string eop;
    std::string banner;
    std::string icon;
    std::string developer;
    std::string description;
};

struct DiscInfo {
    bool valid = false;         // it is this game's disc: its code, its main.dol, and whole
    std::string path;
    std::string game_id;
    std::string title;          // the disc's own
    std::string region;
    std::string error;
};

// Minimal zero-dep flat JSON string/int extractor for game.json.
inline std::string json_get_string(const std::string& json, const std::string& key) {
    const std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return "";
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return "";
    pos = json.find_first_not_of(" \t\r\n", pos + 1);
    if (pos == std::string::npos || json[pos] != '"') return "";
    ++pos;
    std::string out;
    while (pos < json.size() && json[pos] != '"') {
        if (json[pos] == '\\' && pos + 1 < json.size()) {
            char c = json[++pos];
            auto hex = [&](size_t at) { return at + 4 <= json.size() ? uint32_t(std::strtoul(json.substr(at, 4).c_str(), nullptr, 16)) : 0u; };
            if (c == 'n') out.push_back('\n');
            else if (c == 't') out.push_back('\t');
            else if (c == 'u') {                    // \u00e9, or two of them for one sign beyond the first 65536
                uint32_t u = hex(pos + 1);
                pos += 4;
                if (u >= 0xD800 && u < 0xDC00 && pos + 6 < json.size() && json[pos + 1] == '\\' && json[pos + 2] == 'u') { u = 0x10000 + ((u - 0xD800) << 10) + (hex(pos + 3) - 0xDC00); pos += 6; }
                if (u < 0x80) out.push_back(char(u));
                else if (u < 0x800) { out.push_back(char(0xC0 | u >> 6)); out.push_back(char(0x80 | (u & 63))); }
                else if (u < 0x10000) { out.push_back(char(0xE0 | u >> 12)); out.push_back(char(0x80 | (u >> 6 & 63))); out.push_back(char(0x80 | (u & 63))); }
                else { out.push_back(char(0xF0 | u >> 18)); out.push_back(char(0x80 | (u >> 12 & 63))); out.push_back(char(0x80 | (u >> 6 & 63))); out.push_back(char(0x80 | (u & 63))); }
            }
            else out.push_back(c);
        } else {
            out.push_back(json[pos]);
        }
        ++pos;
    }
    return out;
}

inline int json_get_int(const std::string& json, const std::string& key, int def = 0) {
    const std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return def;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return def;
    pos = json.find_first_not_of(" \t\r\n", pos + 1);
    if (pos == std::string::npos) return def;
    char* end = nullptr;
    long v = std::strtol(json.c_str() + pos, &end, 10);
    return (end != json.c_str() + pos) ? static_cast<int>(v) : def;
}

// An object in a JSON text, as its own text.
inline std::string json_object(const std::string& json, const std::string& key) {
    size_t pos = json.find("\"" + key + "\"");
    if (pos == std::string::npos || (pos = json.find_first_not_of(" \t\r\n:", pos + key.size() + 2)) == std::string::npos || json[pos] != '{') return "";
    int depth = 0;
    const size_t start = pos;
    for (bool quoted = false; pos < json.size(); ++pos) {
        const char c = json[pos];
        if (quoted) {
            if (c == '\\') ++pos;
            else if (c == '"') quoted = false;
        } else if (c == '"') quoted = true;
        else if (c == '{') ++depth;
        else if (c == '}' && --depth == 0) return json.substr(start, pos - start + 1);
    }
    return "";
}

// The objects of an array in a JSON text, each as its own text.
inline std::vector<std::string> json_objects(const std::string& json, const std::string& key) {
    std::vector<std::string> out;
    size_t pos = json.find("\"" + key + "\"");
    if (pos == std::string::npos || (pos = json.find('[', pos)) == std::string::npos) return out;
    int depth = 0;
    size_t start = 0;
    for (bool quoted = false; ++pos < json.size();) {
        const char c = json[pos];
        if (quoted) {
            if (c == '\\') ++pos;
            else if (c == '"') quoted = false;
        } else if (c == '"') quoted = true;
        else if (c == '{' && depth++ == 0) start = pos;
        else if (c == '}' && --depth == 0) out.push_back(json.substr(start, pos - start + 1));
        else if (c == ']' && depth == 0) break;
    }
    return out;
}

inline bool read_game(const std::string& txt, GameManifest& out) {
    auto s = [&](const char* k, const std::string& def = "") {
        std::string v = json_get_string(txt, k);
        return v.empty() ? def : v;
    };
    out.console = s("console", "gc");
    out.id = s("id", out.id);
    out.title = s("title", out.id);
    out.slug = s("slug", out.id);
    out.version = s("version", "0.1.0");
    out.core = s("core");
    out.core_base = s("core_base");
    out.saves_before = s("saves_before");
    out.core_sha256 = s("core_sha256");
    out.main_dol_sha256 = s("main_dol_sha256");
    out.target_fps = json_get_int(txt, "target_fps", 0);
    out.idle = s("idle");
    out.rel_images = s("rel_images");
    out.shader_seed = s("shader_seed");
    out.kami = s("kami");
    out.eop = s("eop");
    out.banner = s("banner");
    out.icon = s("icon");
    out.developer = s("developer");
    out.description = s("description");
    return !out.id.empty();
}

// game.json: one game, or a program with several. A program has its own title and slug, and its games in "games".
inline bool load_program(const fs::path& path, GameManifest& program, std::vector<GameManifest>& games) {
    std::ifstream in(path);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string txt = ss.str();
    if (!read_game(txt, program)) return false;
    for (const std::string& one : json_objects(txt, "games")) {
        GameManifest g;
        if (read_game(one, g)) games.push_back(g);
    }
    if (games.empty()) games.push_back(program);
    return true;
}

inline std::string region_name(char code) {
    switch (code) {
        case 'E': return "USA";
        case 'P': return "Europe";
        case 'J': return "Japan";
        case 'K': return "Korea";
        default: return std::string(1, code);
    }
}

// The disc at `path`: which of the games it is (-1: none of them), and what the window says about it.
inline int inspect_disc(const std::string& path, const std::vector<GameManifest>& games, DiscInfo& d) {
    d = DiscInfo{};
    d.path = path;
    if (path.empty()) return -1;
    std::vector<TnrpGame> list;
    for (const auto& g : games) list.push_back({g.id.c_str(), g.main_dol_sha256.c_str(), g.title.c_str()});
    char err[300] = "";
    const int game = tnrp_disc_game(path.c_str(), list.data(), int(list.size()), err, sizeof err);
    d.error = err;
    if (game < 0) return -1;
    std::ifstream f(fs::u8path(path), std::ios::binary);
    char head[0x60]{};
    f.read(head, sizeof head);
    d.game_id.assign(head, 6);
    d.title.assign(head + 0x20, strnlen(head + 0x20, 0x40));
    while (!d.title.empty() && d.title.back() == ' ') d.title.pop_back();
    d.region = region_name(d.game_id[3]);
    d.valid = true;
    return game;
}

}  // namespace tnrp
