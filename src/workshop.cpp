#include "workshop.hpp"
#include "gmod_finder.hpp"

#include <charconv>
#include <cstdint>
#include <fstream>
#include <random>
#include <string>
#include <vector>
#ifndef _WIN32
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace gmod::workshop {
namespace {
namespace fs = std::filesystem;

std::string item_id(std::string_view input) {
    for (std::string_view prefix : {"https://steamcommunity.com/sharedfiles/filedetails",
                                    "https://steamcommunity.com/workshop/filedetails"}) {
        if (input.substr(0, prefix.size()) != prefix) continue;
        input.remove_prefix(prefix.size());
        if (input.substr(0, 1) == "/") input.remove_prefix(1);
        if (input.substr(0, 1) != "?") return {};
        input.remove_prefix(1);
        input = input.substr(0, input.find('#'));
        while (input.substr(0, 3) != "id=") {
            auto next = input.find('&');
            if (next == input.npos) return {};
            input.remove_prefix(next + 1);
        }
        input.remove_prefix(3);
        input = input.substr(0, input.find('&'));
        break;
    }
    if (input.empty()) return {};
    std::uint64_t id = 0;
    const auto end = input.data() + input.size();
    auto parsed = std::from_chars(input.data(), end, id);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !id) return {};
    return std::to_string(id);
}

// Передаём аргументы напрямую процессу, без командной оболочки.
Status download(const fs::path& client, const fs::path& dir, const std::string& id) {
#ifdef _WIN32
    auto args = L"\"" + client.wstring() + L"\" +force_install_dir \"" + dir.wstring()
        + L"\" +login anonymous +workshop_download_item 4000 "
        + std::wstring(id.begin(), id.end()) + L" validate +quit";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(client.c_str(), args.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process))
        return Status::client_unavailable;
    CloseHandle(process.hThread);
    DWORD code = 1;
    bool ok = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0
        && GetExitCodeProcess(process.hProcess, &code) && code == 0;
    CloseHandle(process.hProcess);
#else
    std::string args[] = {client.string(), "+force_install_dir", dir.string(),
        "+login", "anonymous", "+workshop_download_item", "4000", id, "validate", "+quit"};
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t pid;
    if (posix_spawn(&pid, client.c_str(), nullptr, nullptr, argv.data(), environ))
        return Status::client_unavailable;
    int code;
    pid_t result;
    do { result = waitpid(pid, &code, 0); } while (result == -1 && errno == EINTR);
    bool ok = result == pid && WIFEXITED(code) && WEXITSTATUS(code) == 0;
#endif
    return ok ? Status::installed : Status::download_failed;
}

struct Staging {
    fs::path dir;
    ~Staging() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }
};

bool regular_directory(const fs::path& path) {
#ifdef _WIN32
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return false;
#endif
    return fs::is_directory(fs::symlink_status(path));
}
} // namespace

static Result install_impl(const fs::path& game, const fs::path& steamcmd, const std::string& id) try {
    if (id.empty()) return {Status::invalid_item};
    auto root = gmod::validate_selection(game);
    if (!root || !regular_directory(*root / "garrysmod")) return {Status::invalid_game};
    auto addons = *root / "garrysmod" / "addons";
    fs::create_directory(addons);
    if (!regular_directory(addons)) return {Status::filesystem_error};
    auto target = addons / ("pgl_" + id + ".gma");
    auto existing = fs::symlink_status(target);
    if (fs::is_regular_file(existing)) return {Status::already_installed, target};
    if (fs::exists(existing)) return {Status::filesystem_error};
    if (!steamcmd.is_absolute() || !fs::is_regular_file(steamcmd))
        return {Status::client_unavailable};

    // Новая папка для каждого запроса исключает установку из старого кэша.
    auto temp = *root / (".pgl-" + id + "-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(temp)) return {Status::filesystem_error};
    Staging staging{temp};
    auto status = download(steamcmd, temp, id);
    if (status != Status::installed) return {status};
    auto content = temp;
    for (const auto& part : fs::path("steamapps/workshop/content/4000") / id) {
        content /= part;
        if (!regular_directory(content)) return {Status::download_failed};
    }

    fs::path archive;
    for (const auto& entry : fs::directory_iterator(content)) {
        if (!fs::is_regular_file(entry.symlink_status()) ||
            !detail::named(entry.path().extension(), ".gma")) continue;
        if (!archive.empty()) return {Status::unsupported_content};
        archive = entry.path();
    }
    if (archive.empty()) return {Status::unsupported_content};
    std::ifstream stream(archive, std::ios::binary);
    char magic[4];
    if (!stream.read(magic, 4) || std::string_view(magic, 4) != "GMAD" ||
        fs::file_size(archive) < 32) return {Status::unsupported_content};
    stream.close();

    // Публикуем готовый файл без перезаписи существующего аддона.
    std::error_code ec;
    fs::create_hard_link(archive, target, ec);
    if (ec) {
        // На томах без жёстких ссылок перемещаем уже загруженный файл.
        if (fs::exists(fs::symlink_status(target))) return {Status::filesystem_error};
        fs::rename(archive, target);
    }
    return {Status::installed, target};
} catch (const std::system_error&) {
    return {Status::filesystem_error};
}

void log_result(std::string_view id, Status status) noexcept;

Result install(const fs::path& game, const fs::path& steamcmd, std::string_view item) {
    const auto id = item_id(item);
    auto result = install_impl(game, steamcmd, id);
    log_result(id, result.status);
    return result;
}
} // namespace gmod::workshop
