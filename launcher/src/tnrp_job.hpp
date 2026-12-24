// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Taking in a disc or an HD pack in the background. The work is done by tnrp_import.c.

#include "tnrp_pack.hpp"

#include <atomic>
#include <memory>
#include <thread>

namespace tnrp {

class Import {
    std::thread thread_;
    std::atomic<bool> over_{false};
    std::unique_ptr<TnrpProgress> p_;
public:
    enum Kind { Disc, Textures, Movies };
    Kind kind = Disc;
    size_t game = 0;            // the game it was started for
    int found = -1;             // Disc: the game the disc is of
    std::string source;         // what it was made from
    std::string result;         // the plain disc, or the pack's folder
    std::string error;          // empty when it worked

    ~Import() { stop(); }
    bool running() const { return thread_.joinable(); }
    int percent() const {
        if (!p_) return 0;                          // the import counts on its own thread
        const uint64_t total = __atomic_load_n(&p_->total, __ATOMIC_RELAXED), now = __atomic_load_n(&p_->done, __ATOMIC_RELAXED) + __atomic_load_n(&p_->cur, __ATOMIC_RELAXED);
        return total ? int(std::min<uint64_t>(100, now * 100 / total)) : 0;
    }
    void cancel() { if (running()) SDL_SetAtomicInt(&p_->cancel, 1); }
    void stop() { cancel(); if (running()) thread_.join(); }

    // folder_of: the folder each game keeps its unpacked disc in
    void disc(const std::string& file, const std::vector<GameManifest>& games, size_t for_game, const std::vector<fs::path>& folder_of) {
        begin(Disc, for_game);
        source = file;
        thread_ = std::thread([this, file, games, for_game, folder_of] {
            std::vector<TnrpGame> list;
            for (const auto& g : games) list.push_back({g.id.c_str(), g.main_dol_sha256.c_str(), g.title.c_str()});
            char err[300] = "";
            const fs::path incoming = folder_of[for_game] / "incoming";
            std::error_code ec;
            fs::remove_all(incoming, ec);
            fs::create_directories(incoming, ec);
            found = tnrp_import_disc(file.c_str(), list.data(), int(list.size()), int(for_game), incoming.u8string().c_str(), p_.get(), err, sizeof err);
            if (found >= 0) {
                const std::string name = games[size_t(found)].id + ".iso";
                const fs::path home = folder_of[size_t(found)] / "disc";
                fs::create_directories(home, ec);
                fs::rename(incoming / name, home / name, ec);           // takes the place of the one unpacked before
                if (ec) std::snprintf(err, sizeof err, "The unpacked disc can't be put in its place.");
                else result = (home / name).u8string();
            }
            fs::remove_all(incoming, ec);
            error = err;
            over_ = true;
        });
    }
    void pack(const std::string& file, const GameManifest& meta, size_t for_game, const fs::path& folder, bool movies) {
        begin(movies ? Movies : Textures, for_game);
        source = file;
        thread_ = std::thread([this, file, meta, folder, movies] {
            const fs::path incoming = folder / "incoming-pack", home = folder / (movies ? "hd-movies" : "hd-textures");
            std::error_code ec;
            fs::remove_all(incoming, ec);
            fs::create_directories(incoming, ec);
            char err[300] = "", root[4096] = "";
            if (tnrp_import_pack(file.c_str(), incoming.u8string().c_str(), 0, p_.get(), root, sizeof root, err, sizeof err)) {
                const PackCheck c = check_pack(fs::u8path(root), meta.id, movies);
                if (!c.ok) std::snprintf(err, sizeof err, "%s", c.text.c_str());
                else {
                    // each one gets a folder of its own: the pack from before stays until this one is linked
                    fs::path at = home;
                    for (int n = 2; fs::exists(at, ec); ++n) at = folder / (home.filename().u8string() + "-" + std::to_string(n));
                    fs::rename(c.root, at, ec);
                    if (ec) std::snprintf(err, sizeof err, "The unpacked HD pack can't be put in its place.");
                    else result = at.u8string();
                }
            }
            fs::remove_all(incoming, ec);
            error = err;
            over_ = true;
        });
    }
    // True once, when it has ended.
    bool ended() {
        if (!running() || !over_) return false;
        thread_.join();
        return true;
    }
private:
    void begin(Kind k, size_t for_game) {
        stop();
        over_ = false;
        kind = k;
        game = for_game;
        found = -1;
        result.clear();
        error.clear();
        p_ = std::make_unique<TnrpProgress>();
        SDL_SetAtomicInt(&p_->cancel, 0);
    }
};

// Find my files: the search of the Nimbus 2.4 launcher (tnrp_find.inc), on a thread of its own.
class Search {
    std::thread thread_;
    std::unique_ptr<TnrpFind> f_;
public:
    ~Search() { stop(); }
    bool running() const { return thread_.joinable() && SDL_GetAtomicInt(&f_->state) != 2; }
    void cancel() { if (f_) SDL_SetAtomicInt(&f_->cancel, 1); }
    void stop() { cancel(); if (thread_.joinable()) thread_.join(); }
    int percent() const { return f_ ? tnrp_find_percent(f_.get()) : 0; }
    int count() const { return f_ ? SDL_GetAtomicInt(&f_->count) : 0; }
    std::string note() const { return f_ ? f_->note[SDL_GetAtomicInt(&f_->note_i) & 1] : ""; }
    const TnrpFound& item(int i) const { return f_->item[i]; }
    bool best(int i, bool linked) const { return tnrp_find_best(f_.get(), i, linked) != 0; }

    void start(const std::vector<GameManifest>& games, const std::string& home, const std::vector<std::string>& known, const std::vector<std::string>& drives, const std::string& skip) {
        stop();
        f_ = std::make_unique<TnrpFind>();                          // all zero
        SDL_SetAtomicInt(&f_->state, 1);
        f_->t0 = SDL_GetTicks();
        thread_ = std::thread([this, games, home, known, drives, skip] {
            std::vector<TnrpGame> list;
            for (const auto& g : games) list.push_back({g.id.c_str(), g.main_dol_sha256.c_str(), g.title.c_str()});
            std::vector<const char*> k, d;
            for (const auto& s : known) k.push_back(s.c_str());
            for (const auto& s : drives) d.push_back(s.c_str());
            tnrp_find(list.data(), int(list.size()), home.c_str(), k.data(), int(k.size()), d.data(), int(d.size()), skip.c_str(), f_.get());
        });
    }
};

}  // namespace tnrp
