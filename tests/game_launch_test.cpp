#include "game_launch.hpp"
#include <iostream>
#include <random>

namespace fs = std::filesystem;
#define CHECK(expr) do { if (!(expr)) { std::cerr << #expr << '\n'; return 1; } } while (false)

int main() {
    const auto root = fs::temp_directory_path() / ("pgl launch " + std::to_string(std::random_device{}()));
    CHECK(fs::create_directory(root));
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
    CHECK(!gmod::launch::direct(root, "").ok);

    const auto script = root / "hl2.sh";
    std::ofstream(script) << R"(#!/bin/sh
printf '%s\n' "$@" > arguments
)";
    fs::permissions(script, fs::perms::owner_all);
    CHECK(!gmod::launch::direct(root, "\"bad").ok);
    auto result = gmod::launch::direct(root, R"args(-console "two words" "$(touch unexpected)")args");
    CHECK(result.ok);
    int status;
    CHECK(waitpid(result.pid, &status, 0) == result.pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    std::ifstream input(root / "arguments");
    std::string line;
    CHECK(std::getline(input, line) && line == "-console");
    CHECK(std::getline(input, line) && line == "two words");
    CHECK(std::getline(input, line) && line == "$(touch unexpected)");
    CHECK(!fs::exists(root / "unexpected"));

    CHECK(setenv("HOME", root.c_str(), 1) == 0);
    auto apps = root / ".local/share/Steam/steamapps";
    auto proton = apps / "common/Proton - Experimental";
    auto runtime = apps / "common/SteamLinuxRuntime_4";
    fs::create_directories(proton);
    fs::create_directories(runtime);
    fs::create_directories(apps / "compatdata/4000/pfx");
    fs::copy_file(script, proton / "proton");
    fs::copy_file(script, runtime / "_v2-entry-point");
    std::ofstream(proton / "toolmanifest.vdf") << "\"require_tool_appid\" \"4183110\"";
    auto cmd = gmod::launch::proton_command(root / "gmod_win64.exe");
    CHECK(cmd.size() == 9 && cmd[3] == runtime / "_v2-entry-point");
    CHECK(cmd.back() == root / "gmod_win64.exe");

    // Record the exact command passed to either wrapper without starting a game
    // or asking Nix to download anything.
    CHECK(setenv("PATH", root.c_str(), 1) == 0);
    auto run = [&](bool fhs) {
        auto child = gmod::launch::start_proton(root, cmd, "-console \"two words\"", fhs);
        if (!child.ok || waitpid(child.pid, &status, 0) != child.pid ||
            !WIFEXITED(status) || WEXITSTATUS(status)) return std::vector<std::string>{};
        std::ifstream log(root / "arguments");
        std::vector<std::string> lines;
        while (std::getline(log, line)) lines.push_back(line);
        return lines;
    };
    auto expected = cmd;
    expected.insert(expected.end(), {"-console", "two words"});
    fs::copy_file(script, root / "nix");
    auto fallback = expected;
    fallback.insert(fallback.begin(), {"--extra-experimental-features", "nix-command flakes",
        "shell", "nixpkgs#steam-run-free", "--command", "steam-run"});
    CHECK(run(true) == fallback);
    fs::copy_file(script, root / "steam-run");
    CHECK(run(true) == expected);
    expected.erase(expected.begin(), expected.begin() + 4);
    CHECK(run(false) == expected);
}
