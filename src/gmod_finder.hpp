#pragma once

#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace gmod {
namespace detail {
namespace fs = std::filesystem;

inline bool is_game(const fs::path& root) {
    std::error_code ec;
    return fs::is_regular_file(root / "garrysmod" / "gameinfo.txt", ec);
}

inline std::vector<fs::path> search_roots() {
    std::vector<fs::path> roots;
#ifdef _WIN32
    wchar_t home[32768];
    DWORD length = GetEnvironmentVariableW(L"USERPROFILE", home, 32768);
    if (length && length < 32768) roots.emplace_back(home);
    const DWORD drives = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(drives & (1u << i))) continue;
        wchar_t drive[] = L"A:\\";
        drive[0] = static_cast<wchar_t>(L'A' + i);
        const auto type = GetDriveTypeW(drive);
        if (type == DRIVE_FIXED || type == DRIVE_REMOVABLE) roots.emplace_back(drive);
    }
#else
    if (const char* home = std::getenv("HOME"); home && *home) roots.emplace_back(home);
    for (auto dir : {"/games", "/opt", "/mnt", "/media", "/run/media"})
        roots.emplace_back(dir);
#endif
    return roots;
}

inline bool named(const fs::path& path, std::string_view target) {
    const auto name = (path.has_filename() ? path : path.parent_path()).filename().native();
    if (name.size() != target.size()) return false;
    for (std::size_t i = 0; i < name.size(); ++i) {
        auto c = name[i];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c != target[i]) return false;
    }
    return true;
}

inline std::optional<std::filesystem::path> scan(
    const std::filesystem::path& root, int depth = 4) {
    namespace fs = std::filesystem;
    if (detail::named(root, "garrysmod") && detail::is_game(root)) return root;
    if (depth <= 0) return std::nullopt;
    std::error_code ec;
    fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        const auto name = path.filename();
        if (name.native().front() == '.' || name == "node_modules") continue;
        if (detail::named(name, "steamapps")) continue;
        if (depth == 1 && !detail::named(name, "garrysmod")) continue;
#ifdef _WIN32
        if (name == L"Windows" || name == L"AppData" || name == L"ProgramData") continue;
        const auto attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)
            || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
#else
        std::error_code status_error;
        if (!fs::is_directory(it->symlink_status(status_error))) continue;
#endif
        if (auto game = scan(path, depth - 1)) return game;
    }
    return std::nullopt;
}

inline std::optional<fs::path> outside_steam(const fs::path& root) {
    if (root.empty()) return std::nullopt;
    std::error_code ec;
    const auto resolved = std::filesystem::canonical(root, ec);
    if (ec) return std::nullopt;
    for (const auto& part : resolved)
        if (detail::named(part, "steamapps")) return std::nullopt;
    return resolved;
}
} // namespace detail

inline std::optional<std::filesystem::path> find_in_folder(
    const std::filesystem::path& root, int depth = 4) {
    const auto path = detail::outside_steam(root);
    return path ? detail::scan(*path, depth) : std::nullopt;
}

// При ручном выборе имя папки не важно. Проверяем только саму выбранную папку.
inline std::optional<std::filesystem::path> validate_selection(
    const std::filesystem::path& folder) {
    const auto path = detail::outside_steam(folder);
    if (path && detail::is_game(*path)) return path;
    return std::nullopt;
}

// TODO для интерфейса
// 1. При запуске вызови gmod::find_installation() в фоновом потоке.
//    Если папка GarrysMod найдена, используй полученный путь без диалога.
// 2. Если вернулся std::nullopt, покажи «Игра не найдена. Укажите папку игры»
//    и открой диалог выбора папки. Нужен корень игры, внутри которого лежит garrysmod.
// 3. Передай выбранный путь в gmod::validate_selection(folder). Если вернулся
//    std::nullopt, предложи выбрать другую папку. При отмене закрой диалог.

// Возвращает корень GarrysMod или std::nullopt. Явный путь ограничивает поиск.
inline std::optional<std::filesystem::path> find_installation(
    const std::filesystem::path& search_root = {}) {
    if (!search_root.empty()) return find_in_folder(search_root);
    for (const auto& root : detail::search_roots())
        if (auto game = find_in_folder(root)) return game;
    return std::nullopt;
}
} // namespace gmod
