// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// HD texture packs: is a folder one, and is it this game's? The same rules for every game.

#include "tnrp_disc.hpp"

#include <cctype>

namespace tnrp {

inline std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// tex1_64x64_0123456789abcdef_14.png and the like
inline bool is_texture(const fs::path& file) {
    const std::string name = lower(file.filename().u8string());
    return name.rfind("tex1_", 0) == 0 && name.size() > 9 && (name.compare(name.size() - 4, 4, ".png") == 0 || name.compare(name.size() - 4, 4, ".dds") == 0);
}

inline std::string file_text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// The game a pack says it is for, or "".
inline std::string pack_game(const fs::path& manifest) {
    const std::string text = file_text(manifest);
    for (const char* key : {"game", "game_id", "gameId", "id"}) {
        std::string v = json_get_string(text, key);
        for (char& c : v) c = char(std::toupper(static_cast<unsigned char>(c)));
        if (v.size() == 6 && std::all_of(v.begin(), v.end(), [](unsigned char c) { return std::isalnum(c); })) return v;
    }
    return "";
}

struct PackCheck { bool ok = false; int files = 0; fs::path root; std::string text; };

// A folder in a folder in a folder: the pack is where its files or its sizes (2x, 4x ...) are.
inline fs::path pack_root(fs::path folder) {
    std::error_code ec;
    for (int level = 0; level < 4; ++level) {
        std::vector<fs::path> folders;
        bool here = false;
        for (const auto& e : fs::directory_iterator(folder, ec)) {
            const std::string name = lower(e.path().filename().u8string());
            if (name.empty() || name[0] == '.' || name == "__macosx") continue;
            if (!e.is_directory(ec)) here |= is_texture(e.path()) || name == "manifest.json";
            else if (name.size() < 8 && std::isdigit(static_cast<unsigned char>(name[0])) && name.find('x') != std::string::npos) here = true;
            else folders.push_back(e.path());
        }
        if (here || folders.size() != 1) break;
        folder = folders[0];
    }
    return folder;
}

// movies: a pack of HD movies for the renderer (MoviePlayer::load_pack), else textures.
inline PackCheck check_pack(const fs::path& folder, const std::string& game_id, bool movies) {
    PackCheck r;
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) { r.text = "The folder of the HD pack isn't there any more."; return r; }
    r.root = pack_root(folder);
    const std::string made_for = pack_game(r.root / "manifest.json");
    if (movies) {
        const std::string text = file_text(r.root / "manifest.json");
        if (text.find("nimbus.movies.v1") != std::string::npos)
            for (const std::string& m : json_objects(text, "movies")) {
                const std::string file = json_get_string(m, "file");
                if (!file.empty() && fs::is_regular_file(r.root / fs::u8path(file), ec)) ++r.files;
            }
    } else {
        for (auto it = fs::recursive_directory_iterator(r.root, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (is_texture(it->path())) ++r.files;
    }
    if (!made_for.empty() && made_for != game_id) r.text = "This HD pack is for " + made_for + ", not for " + game_id + ".";
    else if (!r.files) r.text = movies ? "This isn't a pack of HD movies." : "There are no GameCube textures in it (tex1_... as PNG or DDS).";
    else { r.ok = true; r.text = std::to_string(r.files) + (movies ? " movies" : " textures"); }
    return r;
}

}  // namespace tnrp
