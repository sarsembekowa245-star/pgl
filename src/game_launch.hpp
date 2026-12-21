#pragma once

#include <filesystem>
#include <string>
#include <vector>
#include <system_error>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace gmod::launch {
namespace fs = std::filesystem;

struct Result {
    std::string message;
    bool ok = false;
#ifndef _WIN32
    pid_t pid = -1;
    int errorCode = 0;
#endif
};

#ifndef _WIN32
// Split quoted options without interpreting shell commands or expanding variables.
inline bool split(const std::string& text, std::vector<std::string>& args) {
    std::string word;
    bool quoted = false, started = false;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '"') {
            quoted = !quoted;
        } else if (c == '\\' && i + 1 < text.size() && text[i + 1] == '"') {
            word += text[++i];
        } else if (!quoted && (c == ' ' || c == '\t')) {
            if (started) args.push_back(word);
            word.clear();
            started = false;
            continue;
        } else {
            word += c;
        }
        started = true;
    }
    if (started) args.push_back(word);
    return !quoted;
}

inline Result spawn(const fs::path& root, std::vector<std::string> args, const std::string& options) {
    if (!split(options, args)) return {"Unclosed quote in launch options."};
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (err) return {std::generic_category().message(err)};
    err = posix_spawn_file_actions_addchdir_np(&actions, root.c_str());
    pid_t pid = -1;
    if (!err) err = posix_spawnp(&pid, argv.front(), &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (err) return {args.front() + ": " + std::generic_category().message(err), false, -1, err};
    return {"Started " + fs::path(args.front()).filename().string(), true, pid};
}

// On NixOS, pressure-vessel expects the FHS layout provided by steam-run.
// Keep every path and launch option as a separate argument, including in Nix.
inline Result start_proton(const fs::path& root, std::vector<std::string> command,
                           const std::string& options, bool needsFhs) {
    if (needsFhs) {
        command.insert(command.begin(), "steam-run");
        auto result = spawn(root, command, options);
        if (result.errorCode != ENOENT) {
            if (result.ok) result.message = "Starting Proton in steam-run...";
            return result;
        }
        command.insert(command.begin(), {"nix", "--extra-experimental-features",
            "nix-command flakes", "shell", "nixpkgs#steam-run-free", "--command"});
    }
    auto result = spawn(root, command, options);
    if (result.ok) result.message = needsFhs ? "Preparing steam-run via Nix for Proton..."
                                             : "Starting with Proton Experimental...";
    else if (needsFhs && result.errorCode == ENOENT)
        result.message = "Proton on NixOS needs steam-run or nix in PATH.";
    return result;
}

// Use the existing game prefix and the runtime specified by Proton Experimental.
inline std::vector<std::string> proton_command(const fs::path& exe) {
    const char* home = std::getenv("HOME");
    if (!home || !*home) return {};
    for (auto base : {".local/share/Steam", ".steam/steam"}) {
        const auto steam = fs::path(home) / base;
        const auto apps = steam / "steamapps";
        const auto tools = apps / "common";
        const auto proton = tools / "Proton - Experimental";
        const auto prefix = apps / "compatdata/4000";
        if (!fs::is_directory(prefix / "pfx") || access((proton / "proton").c_str(), X_OK)) continue;
        std::ifstream manifest(proton / "toolmanifest.vdf");
        std::string line;
        while (std::getline(manifest, line)) {
            if (line.find("require_tool_appid") == std::string::npos) continue;
            const auto runtime = tools / (line.find("4183110") != std::string::npos
                ? "SteamLinuxRuntime_4" : "SteamLinuxRuntime_sniper") / "_v2-entry-point";
            if (access(runtime.c_str(), X_OK)) break;
            return {"/usr/bin/env", "STEAM_COMPAT_CLIENT_INSTALL_PATH=" + steam.string(),
                "STEAM_COMPAT_DATA_PATH=" + prefix.string(), runtime.string(), "--verb=run", "--",
                (proton / "proton").string(), "run", exe.string()};
        }
    }
    return {};
}
#endif

inline Result direct(const fs::path& root, const std::string& options) try {
#ifndef _WIN32
    for (auto name : {"hl2.sh", "gmod.sh", "gmod_linux64", "gmod_linux", "hl2_linux"}) {
        auto file = root / name;
        if (fs::is_regular_file(file) && access(file.c_str(), X_OK) == 0)
            return spawn(root, {file.string()}, options);
    }
#endif
    for (auto name : {"gmod_win64.exe", "gmod.exe", "hl2.exe"}) {
        auto exe = root / name;
        if (!fs::is_regular_file(exe)) continue;
#ifdef _WIN32
        auto result = ShellExecuteW(nullptr, L"open", exe.c_str(), fs::u8path(options).c_str(),
                                    root.c_str(), SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(result) <= 32) return {"Windows could not start the game."};
        return {"Started " + std::string(name), true};
#else
        auto proton = proton_command(exe);
        if (!proton.empty())
            return start_proton(root, proton, options,
                                fs::exists("/etc/NIXOS") && access("/usr/bin/true", X_OK) != 0);
        for (auto wine : {"wine", "wine64"}) {
            auto result = spawn(root, {wine, exe.string()}, options);
            if (result.errorCode != ENOENT) return result;
        }
        return {"Windows game detected. Install Wine or select Steam."};
#endif
    }
    return {"No game executable found in the selected folder."};
} catch (const std::system_error& error) {
    return {error.what()};
}
} // namespace gmod::launch
