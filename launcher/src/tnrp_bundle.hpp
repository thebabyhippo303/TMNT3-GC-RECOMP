// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The one file a player downloads is this launcher with the whole program behind it (packed by onefile.py, read by the Nimbus 2.4 host's own
// nimbushost_bundle.c). It is unpacked once, with a window that shows how far it is, checked at every start, and put right when a file is missing.

#include "tnrp_disc.hpp"
#include "tnrp_settings.hpp"
#include "tnrp_theme.hpp"

#include <atomic>
#include <thread>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

extern "C" {
#include "nimbushost_bundle.h"
}

namespace tnrp {

class Bundle {
    GameManifest program_;
    std::atomic<unsigned long long> done_{0}, total_{1};

    static std::string entry(const char* name) {
        int fd = -1;
        long long off = 0, size = 0;
        if (!nimbus_bundle_raw(name, &fd, &off, &size) || size > (16 << 20)) return "";
        std::ifstream in(fs::u8path(nimbus_bundle_source()), std::ios::binary);
        std::string text(size_t(size), '\0');
        in.seekg(off);
        in.read(text.data(), size);
        return in ? text : "";
    }
    static void set_var(const char* name, const std::string& value) {
#if defined(_WIN32)
        SetEnvironmentVariableA(name, value.empty() ? nullptr : value.c_str());
        _putenv_s(name, value.c_str());
#else
        if (value.empty()) unsetenv(name); else setenv(name, value.c_str(), 1);
#endif
    }
    // Only one of two starts at the same time unpacks; the other waits for it.
    struct Turn {
#if defined(_WIN32)
        HANDLE h = INVALID_HANDLE_VALUE;
        explicit Turn(const fs::path& f) { for (int i = 0; i < 1500; ++i) { h = CreateFileW(f.wstring().c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr); if (h != INVALID_HANDLE_VALUE) break; Sleep(200); } }
        ~Turn() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
#else
        int fd;
        explicit Turn(const fs::path& f) : fd(open(f.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644)) { if (fd >= 0) flock(fd, LOCK_EX); }
        ~Turn() { if (fd >= 0) close(fd); }
#endif
    };
    // Every file as large as it was packed? Virus scanners take files away, and disks run full.
    static bool whole(const fs::path& root) {
        std::error_code ec;
        if (!fs::exists(root / ".complete", ec)) return false;
        std::istringstream list(entry("files"));
        std::string size, name;
        bool any = false;
        while (std::getline(list, size, ' ') && std::getline(list, name)) {
            any = true;
            if (fs::file_size(root / fs::u8path(name), ec) != std::strtoull(size.c_str(), nullptr, 10) || ec) return false;
        }
        return any;
    }
    // Earlier versions of this program, also those of its first releases, which were named by a checksum of 64 signs.
    static void clean(const fs::path& cache, const fs::path& keep) {
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(cache, ec)) {
            const std::string name = e.path().filename().u8string();
            const bool mine = name.rfind("app-", 0) == 0 && name.size() == 20;
            const bool old = name.size() == 64 && name.find_first_not_of("0123456789abcdef") == std::string::npos && fs::exists(e.path() / ".ready", ec);
            if ((mine || old) && e.is_directory(ec) && !fs::equivalent(e.path(), keep, ec)) fs::remove_all(e.path(), ec);
        }
    }
    void window(std::atomic<bool>& over) {
        const uint64_t start = SDL_GetTicks();
        SDL_Window* win = nullptr;
        SDL_Renderer* ren = nullptr;
        ui::FontBank fonts;
        while (!over) {
            SDL_Delay(16);
            if (!win && SDL_GetTicks() - start > 350 && SDL_Init(SDL_INIT_VIDEO)) {        // a quick one needs no window
                const float s = std::clamp(SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()), 1.f, 3.f);
                win = SDL_CreateWindow(program_.title.c_str(), int(520 * s), int(150 * s), SDL_WINDOW_HIGH_PIXEL_DENSITY);
                ren = win ? SDL_CreateRenderer(win, nullptr) : nullptr;
                if (!win || !ren || !fonts.init(ren, s * std::max(1.f, SDL_GetWindowPixelDensity(win)))) break;
                SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            }
            if (!ren) continue;
            for (SDL_Event e; SDL_PollEvent(&e);) {}
            int ow = 520, oh = 150;
            SDL_GetCurrentRenderOutputSize(ren, &ow, &oh);
            SDL_SetRenderScale(ren, float(ow) / 520.f, float(oh) / 150.f);
            const float part = float(double(done_) / double(std::max(1ull, total_.load())));
            ui::fill_grad_v(ren, {0, 0, 520, 150}, ui::kNight1, ui::kNight0);
            fonts.h2.draw(ren, 28, 24, fonts.h2.fit(program_.title, 464), ui::kIvory);
            fonts.body.draw(ren, 28, 58, "Getting ready. This happens once.", ui::kText2);
            ui::fill_rrect(ren, {28, 94, 464, 16}, 8, ui::kTrack, ui::kTrack);
            if (part > 0.04f) ui::fill_rrect(ren, {28, 94, 464 * std::min(part, 1.f), 16}, 8, ui::kTeal, ui::kMint);
            SDL_RenderPresent(ren);
        }
        fonts.destroy();
        if (ren) SDL_DestroyRenderer(ren);
        if (win) SDL_DestroyWindow(win);
    }
public:
    static bool here() { return env("TNRP_APP_DIR").empty() && nimbus_bundle_open(); }

    // The unpacked program, or an empty path and `error`. into: a folder of the player's choice instead of this user's cache.
    fs::path unpacked(bool show, const fs::path& into, std::string& error) {
        const std::string text = entry("program");
        if (text.empty() || !read_game(text, program_)) { error = "This file is damaged or was not downloaded completely. Please download it again."; return {}; }
#if defined(_WIN32)
        const char* var = "LOCALAPPDATA"; const std::string name = "TNRP/" + program_.slug;
#else
        const char* var = "XDG_CACHE_HOME"; const std::string name = "tnrp-" + program_.slug;
#endif
        const std::string before = env(var), other = into.empty() ? env("TNRP_CACHE_DIR") : into.u8string();
        if (!other.empty()) set_var(var, other);
        nimbus_bundle_set_name(other.empty() ? name.c_str() : ".");
        char dir[1024];
        nimbus_bundle_cache_dir(dir, sizeof dir);
        const fs::path cache = fs::u8path(dir).lexically_normal(), root = cache / ("app-" + json_get_string(text, "key"));
        fs::path made;
        {
            Turn turn(cache / "unpacking.lock");
            std::error_code ec;
            if (!whole(root)) {
                fs::remove_all(root, ec);
                const fs::space_info room = fs::space(cache, ec);
                if (!ec && room.available < nimbus_bundle_entry_usize("app") + (64u << 20)) error = "There isn't enough free space. It needs " + std::to_string((nimbus_bundle_entry_usize("app") >> 20) + 64) + " MB in " + cache.u8string() + ".";
                else {
                    std::atomic<bool> over{false};
                    std::thread work([&] {
                        nimbus_bundle_extract_tree("app", [](void* me, unsigned long long d, unsigned long long t) { auto* b = static_cast<Bundle*>(me); b->total_ = t; b->done_ = d; }, this);
                        over = true;
                    });
                    if (show) window(over);
                    work.join();
                    if (!whole(root)) { fs::remove_all(root, ec); error = "The program can't be unpacked into " + cache.u8string() + ". Is the disk full? If not, please download it again."; }
                }
            }
            if (error.empty()) {
                made = root;
                clean(cache, root);
#if !defined(_WIN32)
                for (const auto& e : fs::directory_iterator(root / "bin", ec)) fs::permissions(e.path(), fs::perms(0755), ec);
#endif
            }
        }
        if (!other.empty()) set_var(var, before);
        return made;
    }

    const GameManifest& program() const { return program_; }
};

#if !defined(_WIN32)
// A Linux program carries no icon: it gets one, and its place in the menu of programs (nimbus_install_app_entry of 2.4). TNRP_NO_DESKTOP=1 leaves both out.
inline void menu_entry(const GameManifest& program, const fs::path& icon_file) {
    if (env("TNRP_NO_DESKTOP") == "1") return;
    const std::string xdg = env("XDG_DATA_HOME"), home = env("HOME");
    if (xdg.empty() && home.empty()) return;
    const fs::path base = !xdg.empty() ? fs::u8path(xdg) : fs::u8path(home) / ".local/share";
    const std::string id = "tnrp-" + program.slug;
    std::error_code ec;
    auto write = [&](const fs::path& at, const std::string& data) {
        std::ifstream f(at, std::ios::binary);
        std::ostringstream old;
        if (f && (old << f.rdbuf()) && old.str() == data) return;
        fs::create_directories(at.parent_path(), ec);
        fs::path part = at;
        part += ".tmp";
        { std::ofstream out(part, std::ios::binary | std::ios::trunc); out << data; if (!out.flush()) return; }
        fs::rename(part, at, ec);
    };
    std::ifstream f(icon_file, std::ios::binary);
    std::ostringstream png;
    png << f.rdbuf();
    const fs::path icon = base / "icons/hicolor/256x256/apps" / (id + ".png");
    if (!png.str().empty()) write(icon, png.str());
    std::string exe = "\"", title;
    for (const char c : fs::read_symlink("/proc/self/exe", ec).string()) {              // as the Desktop Entry rules want it
        if (std::strchr("\"`$\\", c)) exe += '\\';
        if (c == '%') exe += '%';
        exe += c;
    }
    for (const char c : program.title) if (static_cast<unsigned char>(c) >= 32) title += c;
    write(base / "applications" / (id + ".desktop"), "[Desktop Entry]\nType=Application\nName=" + title + "\nComment=Bring your own disc\nExec=" + exe + "\"\nIcon=" + icon.string()
          + "\nTerminal=false\nCategories=Game;\nStartupWMClass=" + id + "\n");
}
#endif

}  // namespace tnrp
