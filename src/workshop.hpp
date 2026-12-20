#pragma once

#include <filesystem>
#include <string_view>

namespace gmod::workshop {
enum class Status {
    installed, already_installed, invalid_item, invalid_game,
    client_unavailable, download_failed, unsupported_content, filesystem_error
};

struct Result {
    Status status;
    std::filesystem::path file{};
};

// Для интерфейса. Запускать в фоновом потоке, по одному запросу на SteamCMD.
// game — корень из find_installation() или validate_selection().
// steamcmd — абсолютный путь к установленному клиенту, item — ID или ссылка.
// file заполнен при installed и already_installed. Это локальная установка
// без подписки. После успеха обновить список аддонов.
Result install(const std::filesystem::path& game,
               const std::filesystem::path& steamcmd, std::string_view item);
} // namespace gmod::workshop
