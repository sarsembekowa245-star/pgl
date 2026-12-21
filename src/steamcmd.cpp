#include "steamcmd.hpp"
#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace gmod::steamcmd {
namespace fs = std::filesystem;
namespace {
#ifdef _WIN32
constexpr auto filename = "steamcmd.exe";
constexpr auto url = "https://steamcdn-a.akamaihd.net/client/installer/steamcmd.zip";
fs::path data_dir() {
    const auto* local = _wgetenv(L"LOCALAPPDATA");
    return local && *local ? fs::path(local) / "PGL" : fs::path{};
}
fs::path system_tool(const wchar_t* name) {
    wchar_t buffer[MAX_PATH];
    auto count = GetSystemDirectoryW(buffer, MAX_PATH);
    return count && count < MAX_PATH ? fs::path(buffer) / name : fs::path{};
}
#else
constexpr auto filename = "steamcmd.sh";
constexpr auto url = "https://steamcdn-a.akamaihd.net/client/installer/steamcmd_linux.tar.gz";
fs::path data_dir() {
    if (auto* dir = std::getenv("XDG_DATA_HOME"); dir && fs::path(dir).is_absolute())
        return fs::path(dir) / "pgl";
    const auto* home = std::getenv("HOME");
    return home && *home ? fs::path(home) / ".local/share/pgl" : fs::path{};
}
#endif

// All arguments are generated internally. No shell is involved.
Exit run(std::vector<std::string> args) {
#ifdef _WIN32
    auto program = fs::u8path(args.front());
    if (!program.is_absolute()) return Exit::unavailable;
    std::wstring command;
    for (const auto& arg : args) {
        if (arg.find('"') != std::string::npos) return Exit::failed;
        if (!command.empty()) command += L' ';
        command += L"\"" + fs::u8path(arg).wstring() + L"\"";
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
        return Exit::unavailable;
    CloseHandle(process.hThread);
    DWORD code = 1;
    const bool ok = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0
        && GetExitCodeProcess(process.hProcess, &code) && code == 0;
    CloseHandle(process.hProcess);
#else
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t pid;
    if (posix_spawnp(&pid, argv.front(), nullptr, nullptr, argv.data(), environ))
        return Exit::unavailable;
    int code;
    pid_t result;
    do { result = waitpid(pid, &code, 0); } while (result == -1 && errno == EINTR);
    const bool ok = result == pid && WIFEXITED(code) && WEXITSTATUS(code) == 0;
#endif
    return ok ? Exit::success : Exit::failed;
}

struct TempDir {
    fs::path path;
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
} // namespace

bool usable(const fs::path& client) {
    std::error_code ec;
    if (!client.is_absolute() || !fs::is_regular_file(client, ec)) return false;
#ifdef _WIN32
    return true;
#else
    return access(client.c_str(), X_OK) == 0;
#endif
}

Result find(const fs::path& preferred) {
    if (usable(preferred)) return {preferred, "Using saved SteamCMD."};
    std::vector<fs::path> paths;
    const auto data = data_dir();
    if (!data.empty()) paths.push_back(data / "steamcmd" / filename);
#ifdef _WIN32
    if (auto* env = _wgetenv(L"PATH")) {
        std::wistringstream dirs(env);
        for (std::wstring dir; std::getline(dirs, dir, L';');)
            paths.push_back(fs::path(dir) / filename);
    }
    paths.emplace_back(L"C:\\SteamCMD\\steamcmd.exe");
    for (auto key : {L"USERPROFILE", L"ProgramFiles", L"ProgramFiles(x86)", L"LOCALAPPDATA"}) {
        if (auto* dir = _wgetenv(key)) {
            paths.push_back(fs::path(dir) / "SteamCMD" / filename);
            paths.push_back(fs::path(dir) / "Steam" / filename);
        }
    }
#else
    if (auto* env = std::getenv("PATH")) {
        std::istringstream dirs(env);
        for (std::string dir; std::getline(dirs, dir, ':');) {
            paths.push_back(fs::path(dir) / "steamcmd");
            paths.push_back(fs::path(dir) / filename);
        }
    }
    if (auto* home = std::getenv("HOME")) {
        for (auto dir : {"steamcmd", "SteamCMD", "Steam", ".steam/steamcmd", ".local/share/Steam",
                         ".local/share/steamcmd", ".steam/steam"})
            paths.push_back(fs::path(home) / dir / filename);
    }
    for (auto file : {"/usr/games/steamcmd", "/usr/local/games/steamcmd", "/opt/steamcmd/steamcmd.sh"})
        paths.emplace_back(file);
#endif
    for (const auto& path : paths)
        if (usable(path)) return {path, "SteamCMD found."};
    return {{}, "SteamCMD not found. Click Download SteamCMD or enter its path."};
}

Result download() try {
    const auto data = data_dir();
    if (!data.is_absolute()) return {{}, "Cannot locate your application data folder."};
    const auto dir = data / "steamcmd";
    const auto client = dir / filename;
    if (usable(client)) return {client, "SteamCMD is already downloaded."};
    if (fs::exists(dir)) return {{}, "SteamCMD folder already exists. Check " + dir.u8string()};
    fs::create_directories(data);
    auto temp = data / (".steamcmd-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(temp)) return {{}, "Cannot create a temporary folder."};
    TempDir cleanup{temp};
    const auto unpack = temp / "client";
    const auto archive = temp / "archive";
    fs::create_directory(unpack);
#ifdef _WIN32
    const auto curl = system_tool(L"curl.exe").u8string();
    const auto tar = system_tool(L"tar.exe").u8string();
#else
    const std::string curl = "curl", tar = "tar";
#endif
    auto status = run({curl, "-q", "--fail", "--silent", "--show-error", "--location",
        "--proto", "=https", "--proto-redir", "=https", "--connect-timeout", "15",
        "--max-time", "180", "--max-filesize", "67108864", "--output", archive.u8string(), url});
    if (status == Exit::unavailable) return {{}, "SteamCMD download requires curl."};
    if (status != Exit::success) return {{}, "SteamCMD download failed. Check the connection to Valve."};
#ifdef _WIN32
    status = run({tar, "-xf", archive.u8string(), "-C", unpack.u8string(), "steamcmd.exe"});
#else
    status = run({tar, "--no-same-owner", "--no-same-permissions", "-xzf", archive.string(),
                  "-C", unpack.string()});
#endif
    if (status == Exit::unavailable) return {{}, "SteamCMD extraction requires tar."};
    const auto entry = unpack / filename;
    if (status != Exit::success || !fs::is_regular_file(fs::symlink_status(entry)) || !fs::file_size(entry))
        return {{}, "Invalid SteamCMD archive."};
#ifndef _WIN32
    const auto binary = unpack / "linux32/steamcmd";
    if (!fs::is_directory(fs::symlink_status(unpack / "linux32")) ||
        !fs::is_regular_file(fs::symlink_status(binary)) || !fs::file_size(binary))
        return {{}, "Missing Linux SteamCMD executable."};
    for (const auto& file : {entry, binary})
        fs::permissions(file, fs::perms::owner_exec, fs::perm_options::add);
#endif
    if (!usable(entry)) return {{}, "SteamCMD cannot run from this directory."};
    fs::rename(unpack, dir);
    return {client, "SteamCMD downloaded. It will update on first use."};
} catch (const std::exception& e) {
    return {{}, std::string("SteamCMD setup failed: ") + e.what()};
}

Exit fetch_item(const fs::path& client, const fs::path& dir, const std::string& id) {
    std::vector<std::string> args{client.u8string(), "+force_install_dir", dir.u8string(),
        "+login", "anonymous", "+workshop_download_item", "4000", id, "validate", "+quit"};
#ifndef _WIN32
    if (client.filename() == "steamcmd.sh" && fs::exists("/etc/NIXOS") && access("/bin/bash", X_OK)) {
        args.insert(args.begin(), {"steam-run", "/bin/bash"});
        auto code = run(args);
        if (code != Exit::unavailable) return code;
        args.insert(args.begin(), {"nix", "--extra-experimental-features", "nix-command flakes",
                                   "shell", "nixpkgs#steam-run-free", "--command"});
    }
#endif
    return run(args);
}
} // namespace gmod::steamcmd
