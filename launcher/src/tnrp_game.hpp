// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The running game: started with its log in a file, watched, and what it ended with in words. The same rules for every game.

#include "tnrp_disc.hpp"
#include "tnrp_settings.hpp"

#include <ctime>

namespace tnrp {

class Game {
    SDL_Process* process_ = nullptr;
    bool stopped_ = false;
    fs::path log_;

    std::string log_text() const {
        std::ifstream in(log_, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        return text.str();
    }
    std::vector<std::string> lines() const {
        std::vector<std::string> out;
        std::istringstream in(log_text());
        for (std::string l; std::getline(in, l);) {
            while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
            if (!l.empty()) out.push_back(l);
        }
        return out;
    }
    // The log as the game writes to it. SDL opens a file on Windows so that nobody can read it until it is closed again, and here it is read
    // while the game runs: by this launcher, and by a player who wants to see it.
    static SDL_IOStream* open_log(const fs::path& file) {
#if defined(_WIN32)
        HANDLE h = CreateFileW(file.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return nullptr;
        SDL_IOStream* out = SDL_IOFromDynamicMem();
        if (!out || !SDL_SetPointerPropertyWithCleanup(SDL_GetIOProperties(out), SDL_PROP_IOSTREAM_WINDOWS_HANDLE_POINTER, h,
                                                       [](void*, void* handle) { CloseHandle(handle); }, nullptr)) {
            if (out) SDL_CloseIO(out); else CloseHandle(h);
            return nullptr;
        }
        return out;
#else
        return SDL_IOFromFile(file.u8string().c_str(), "wb");
#endif
    }
    static bool starts(const std::string& s, const char* with) { return s.rfind(with, 0) == 0; }
    static bool progress(const std::string& l) {        // what Kami says while a LAN game is on
        for (const char* w : {"in step", "in session", "joining", "looking for", "hosting", "joined;"}) if (l.find(w) != std::string::npos) return true;
        return false;
    }
public:
    std::string lan;                    // "", "host" or "join"
    bool met = false;                   // LAN: the other player is there
    std::string headline;               // how it ended
    std::vector<std::string> details;   // more about it, when it didn't end by itself
    bool good = true;

    ~Game() { if (process_) { SDL_KillProcess(process_, true); SDL_DestroyProcess(process_); } }
    bool running() const { return process_ != nullptr; }
    const fs::path& log() const { return log_; }

    // Empty when it runs, else why not.
    std::string start(const std::vector<std::string>& args, const std::vector<std::pair<std::string, std::string>>& vars, const fs::path& folder, const fs::path& logs) {
        std::error_code ec;
        fs::create_directories(logs, ec);
        std::vector<fs::path> old;
        for (const auto& e : fs::directory_iterator(logs, ec)) if (e.path().extension() == ".log") old.push_back(e.path());
        std::sort(old.begin(), old.end());
        for (size_t i = 0; i + 9 < old.size(); ++i) fs::remove(old[i], ec);          // the last ten are kept
        char name[64];
        const std::time_t now = std::time(nullptr);
        std::strftime(name, sizeof name, "run-%Y%m%d-%H%M%S.log", std::localtime(&now));
        log_ = logs / name;
        SDL_IOStream* out = open_log(log_);
        if (!out) return "The game's log can't be written. Is the disk full?";
        std::vector<const char*> argv;
        for (const auto& a : args) argv.push_back(a.c_str());
        argv.push_back(nullptr);
        SDL_Environment* e = SDL_CreateEnvironment(true);
        for (const auto& v : vars) {
            if (v.second.empty()) SDL_UnsetEnvironmentVariable(e, v.first.c_str());
            else SDL_SetEnvironmentVariable(e, v.first.c_str(), v.second.c_str(), true);
        }
        const std::string cwd = folder.u8string();
        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, e);
        SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, cwd.c_str());
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_REDIRECT);
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_POINTER, out);
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
        process_ = SDL_CreateProcessWithProperties(props);
        const std::string why = process_ ? "" : std::string("The game can't be started: ") + SDL_GetError();
        SDL_DestroyProperties(props);
        SDL_DestroyEnvironment(e);
        SDL_CloseIO(out);
        stopped_ = met = false;
        headline.clear();
        details.clear();
        good = true;
        return why;
    }

    void stop() { if (process_) { stopped_ = true; SDL_KillProcess(process_, false); } }

    // While a LAN game waits: has the other player come?
    void look() {
        if (!met && !lan.empty() && log_text().find("LAN: in session") != std::string::npos) met = true;
    }

    // True once, when it has ended. headline and details say how.
    bool ended() {
        int code = 0;
        if (!process_ || !SDL_WaitProcess(process_, false, &code)) return false;
        SDL_DestroyProcess(process_);
        process_ = nullptr;
        const std::vector<std::string> all = lines();
        std::string lan_end;
        for (auto l = all.rbegin(); l != all.rend(); ++l) {
            if (!starts(*l, "kami-gc: LAN: ")) continue;
            if (!progress(*l)) { lan_end = l->substr(14); if (starts(lan_end, "LAN: ")) lan_end.erase(0, 5); }
            break;
        }
        if (stopped_) headline = lan.empty() ? "The game was stopped." : "LAN game stopped.";
        else if (!lan.empty() && !lan_end.empty()) { lan_end[0] = char(std::toupper(static_cast<unsigned char>(lan_end[0]))); headline = lan_end; good = code == 0; }
        else if (code == 0) headline = "Game closed.";
        else {
            good = false;
            headline = "The game stopped with an error.";
            for (auto l = all.rbegin(); l != all.rend() && details.empty(); ++l) if (starts(*l, "crash: ")) { headline = "The game crashed."; details.push_back(*l); }
            if (code == 2) for (auto l = all.rbegin(); l != all.rend() && details.empty(); ++l) if (starts(*l, "kami-gc: ")) details.push_back(l->substr(9));
            // Lines in brackets, and those with the name the core's runtime has in every game, are running figures and tell nobody anything here.
            std::vector<std::string> words;
            for (const auto& l : all) if (l[0] != '[' && !starts(l, "SAGAS ")) words.push_back(l);
            const bool killed = code < 0 || (unsigned(code) & 0xC0000000u) == 0xC0000000u;          // a signal, or a Windows exception
            if (killed && details.empty()) headline = "The game crashed.";
            if (details.empty()) for (size_t i = words.size() > 3 ? words.size() - 3 : 0; i < words.size(); ++i) details.push_back(words[i]);
            char number[24];
            std::snprintf(number, sizeof number, code < 0 ? "signal %d" : killed ? "0x%08X" : "code %d", code < 0 ? -code : code);
            details.push_back(std::string(details.empty() ? "It wrote nothing about it" : "It ended") + " (" + number + ").");
        }
        return true;
    }
};

}  // namespace tnrp
