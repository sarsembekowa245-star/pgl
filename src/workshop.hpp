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

// Путь к текстовому журналу для кнопки «Открыть лог».
std::filesystem::path log_path();

// Вызывать в фоновом потоке, по одному запросу на SteamCMD.
// game — проверенный корень, steamcmd — абсолютный путь, item — ID или ссылка.
// При installed и already_installed поле file содержит путь к локальному аддону.
Result install(const std::filesystem::path& game,
               const std::filesystem::path& steamcmd, std::string_view item);
} // namespace gmod::workshop
