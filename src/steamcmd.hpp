#pragma once

#include <filesystem>
#include <string>

namespace gmod::steamcmd {
struct Result {
    std::filesystem::path path;
    std::string message;
};

// Local checks only. Explicitly selected clients take priority.
bool usable(const std::filesystem::path& client);
Result find(const std::filesystem::path& preferred = {});
// Blocking operation. Call from a worker thread.
Result download();

enum class Exit { success, unavailable, failed };
Exit fetch_item(const std::filesystem::path& client, const std::filesystem::path& dir,
                const std::string& id);
} // namespace gmod::steamcmd
