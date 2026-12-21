#include "workshop.hpp"
#include "serost.hpp"

#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <string>

namespace gmod::workshop {
namespace fs = std::filesystem;

fs::path log_path() {
#ifdef _WIN32
    if (const auto* dir = _wgetenv(L"LOCALAPPDATA"); dir && *dir)
        return fs::path(dir) / "PGL/workshop.log";
#else
    if (const auto* dir = std::getenv("XDG_STATE_HOME"); dir && fs::path(dir).is_absolute())
        return fs::path(dir) / "pgl/workshop.log";
    if (const auto* home = std::getenv("HOME"); home && *home)
        return fs::path(home) / ".local/state/pgl/workshop.log";
#endif
    return {};
}

static const char* message(Status status) {
    switch (status) {
        case Status::installed: return "installed";
        case Status::updated: return "updated";
        case Status::removed: return "removed";
        case Status::already_installed: return "already_installed";
        case Status::invalid_item: return "invalid_item";
        case Status::invalid_game: return "invalid_game";
        case Status::client_unavailable: return "client_unavailable";
        case Status::download_failed: return "download_failed";
        case Status::unsupported_content: return "unsupported_content";
        case Status::filesystem_error: return "filesystem_error";
    }
    return "unknown";
}

void log_result(std::string_view id, Status status) noexcept try {
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    const auto path = log_path();
    if (path.empty()) return;
    fs::create_directories(path.parent_path());
    if (!fs::exists(path)) std::ofstream(path, std::ios::app);
    std::fstream log(path, std::ios::binary | std::ios::in | std::ios::out);
    if (!log) return;

    // Вставляем строку перед нижним рисунком, оставляя предыдущие записи.
    constexpr std::streamoff size = sizeof(serost) - 1;
    log.seekg(0, std::ios::end);
    auto end = log.tellg();
    if (end == 0) {
        log << serost << "\nPGL | Steam Workshop | UTC\n";
    } else {
        if (end >= 2 * size) {
            std::string tail(size, ' ');
            log.seekg(-size, std::ios::end);
            if (!log.read(tail.data(), size)) return;
            if (tail == serost) end -= size;
        }
        log.seekp(end);
    }

    auto now = std::time(nullptr);
    std::tm utc{};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    log << std::put_time(&utc, "%Y-%m-%d %H:%M:%S") << " | "
        << (id.empty() ? "-" : id) << " | " << message(status) << '\n' << serost;
} catch (...) {
    // Ошибка журнала не должна менять результат установки.
}
} // namespace gmod::workshop
