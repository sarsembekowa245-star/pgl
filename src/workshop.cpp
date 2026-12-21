#include "workshop.hpp"
#include "steamcmd.hpp"
#include "gmod_finder.hpp"

#include <charconv>
#include <cstdint>
#include <fstream>
#include <random>
#include <string>

namespace gmod::workshop {
namespace fs = std::filesystem;

std::string item_id(std::string_view input) {
    input = input.substr(0, input.find('#'));
    for (std::string_view prefix : {"https://steamcommunity.com/sharedfiles/filedetails",
                                    "https://steamcommunity.com/workshop/filedetails"}) {
        if (input.substr(0, prefix.size()) != prefix) continue;
        input.remove_prefix(prefix.size());
        if (input.substr(0, 1) == "/") input.remove_prefix(1);
        if (input.substr(0, 1) != "?") return {};
        input.remove_prefix(1);
        while (input.substr(0, 3) != "id=") {
            auto next = input.find('&');
            if (next == input.npos) return {};
            input.remove_prefix(next + 1);
        }
        input.remove_prefix(3);
        if (input.find("&id=") != input.npos) return {};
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


namespace {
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
fs::path storage_root(const fs::path& game, const fs::path& client, addons::Source source) {
    if (source == addons::Source::steamcmd) return client.parent_path();
    if (source == addons::Source::workshop) return game.parent_path().parent_path() / "workshop";
    return game;
}

// Only act on a current scanner result. Do not follow links outside a library.
bool matches(const fs::path& game, const fs::path& client, const addons::Entry& item) {
    if (!item.path.is_absolute()) return false;
    auto status = fs::symlink_status(item.path);
    if (item.source == addons::Source::vrmod) {
        if (fs::is_symlink(status)) return false;
    } else if (item.folder ? !fs::is_directory(status) : !fs::is_regular_file(status)) return false;
    auto base = storage_root(game, client, item.source);
    if (!base.is_absolute() || !regular_directory(base)) return false;
    auto parent = item.path.parent_path();
    while (parent != base) {
        if (parent == parent.root_path() || !regular_directory(parent)) return false;
        parent = parent.parent_path();
    }
    for (const auto& entry : addons::list(game, client))
        if (item.path == entry.path && item.id == entry.id && item.folder == entry.folder &&
            item.source == entry.source && item.size == entry.size) return true;
    return false;
}

bool valid_archive(const fs::path& path) {
    if (!fs::is_regular_file(fs::symlink_status(path)) || fs::file_size(path) < 32) return false;
    std::ifstream stream(path, std::ios::binary);
    char magic[4];
    return stream.read(magic, 4) && std::string_view(magic, 4) == "GMAD";
}

fs::path local_target(const fs::path& root, const std::string& id) {
    auto dir = root / "garrysmod/addons";
    fs::create_directory(dir);
    if (!regular_directory(dir)) return {};
    dir /= "gma";
    fs::create_directory(dir);
    if (!regular_directory(dir)) return {};
    return dir / ("pgl_" + id + ".gma");
}

Result publish(const fs::path& archive, const fs::path& target) {
    // The staging file is complete before it becomes visible to the game.
    std::error_code ec;
    fs::create_hard_link(archive, target, ec);
    if (ec) {
        if (fs::exists(fs::symlink_status(target))) return {Status::filesystem_error};
        fs::rename(archive, target);
    }
    return {Status::installed, target};
}
} // namespace

static Result install_impl(const fs::path& game, const fs::path& steamcmd, const std::string& id, const addons::Entry* update = nullptr) try {
    if (id.empty()) return {Status::invalid_item};
    auto root = gmod::validate_selection(game);
    if (!root || !regular_directory(*root / "garrysmod")) return {Status::invalid_game};
    if (update && (update->folder || !matches(*root, steamcmd, *update))) return {Status::filesystem_error};
    auto target = update ? update->path : local_target(*root, id);
    if (target.empty()) return {Status::filesystem_error};
    if (!update && fs::exists(fs::symlink_status(target))) {
        if (valid_archive(target)) return {Status::already_installed, target};
        return {Status::filesystem_error};
    }
    if (!steamcmd.is_absolute() || !fs::is_regular_file(steamcmd))
        return {Status::client_unavailable};

    // Новая папка для каждого запроса исключает установку из старого кэша.
    auto temp = *root / (".pgl-" + id + "-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(temp)) return {Status::filesystem_error};
    Staging staging{temp};
    auto status = gmod::steamcmd::fetch_item(steamcmd, temp, id);
    if (status == gmod::steamcmd::Exit::unavailable) return {Status::client_unavailable};
    if (status != gmod::steamcmd::Exit::success) return {Status::download_failed};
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
    if (archive.empty() || !valid_archive(archive)) return {Status::unsupported_content};

    if (update) {
        // Stage beside the destination so rename never crosses filesystems.
        auto next = target.parent_path() / (".pgl-update-" + std::to_string(std::random_device{}()));
        if (!fs::create_directory(next)) return {Status::filesystem_error};
        Staging cleanup{next};
        fs::copy_file(archive, next / "new.gma");
        if (!matches(*root, steamcmd, *update)) return {Status::filesystem_error};
        fs::rename(next / "new.gma", target);
        return {Status::updated, target};
    }

    return publish(archive, target);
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

Result install_cached(const fs::path& game, const fs::path& client, const addons::Entry& entry) try {
    auto root = gmod::validate_selection(game);
    if (!root || !regular_directory(*root / "garrysmod")) return {Status::invalid_game};
    if (!addons::needs_install(entry) || entry.id.empty() || item_id(entry.id) != entry.id)
        return {Status::invalid_item};
    if (!matches(*root, client, entry)) return {Status::filesystem_error};
    if (!valid_archive(entry.path)) return {Status::unsupported_content};
    auto target = local_target(*root, entry.id);
    if (target.empty()) return {Status::filesystem_error};
    if (fs::exists(fs::symlink_status(target))) return {Status::filesystem_error};
    auto temp = *root / (".pgl-cache-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(temp)) return {Status::filesystem_error};
    Staging staging{temp};
    auto archive = temp / "copy.gma";
    fs::copy_file(entry.path, archive);
    if (fs::file_size(archive) != entry.size || !valid_archive(archive)) return {Status::unsupported_content};
    auto result = publish(archive, target);
    log_result(entry.id, result.status);
    return result;
} catch (const std::system_error&) {
    return {Status::filesystem_error};
}

Result update(const fs::path& game, const fs::path& client, const addons::Entry& entry) {
    auto result = install_impl(game, client, item_id(entry.id), &entry);
    log_result(entry.id, result.status);
    return result;
}

Result remove_addon(const fs::path& game, const fs::path& client, const addons::Entry& entry) try {
    if (!matches(game, client, entry)) return {Status::filesystem_error};
    // Keep a recoverable copy outside every directory scanned by the game.
    auto base = storage_root(game, client, entry.source);
    auto trash = base / ".pgl-removed";
    fs::create_directory(trash);
    if (!regular_directory(trash)) return {Status::filesystem_error};
    auto dest = trash / std::to_string(std::random_device{}());
    if (!fs::create_directory(dest)) return {Status::filesystem_error};
    if (entry.source == addons::Source::vrmod) {
        const auto files = addons::vrmod_files(game);
        if (files.empty()) return {Status::filesystem_error};
        for (const auto& file : files)
            fs::create_directories((dest / file.lexically_relative(game)).parent_path());
        size_t moved = 0;
        for (const auto& file : files) {
            std::error_code ec;
            fs::rename(file, dest / file.lexically_relative(game), ec);
            if (ec) {
                while (moved) {
                    const auto& original = files[--moved];
                    std::error_code ignored;
                    fs::rename(dest / original.lexically_relative(game), original, ignored);
                }
                return {Status::filesystem_error, dest};
            }
            ++moved;
        }
        log_result("vrmod", Status::removed);
        return {Status::removed, dest};
    }
    auto target = dest / entry.path.filename();
    fs::rename(entry.path, target);
    log_result(entry.id, Status::removed);
    return {Status::removed, target};
} catch (const std::system_error&) {
    return {Status::filesystem_error};
}
} // namespace gmod::workshop
