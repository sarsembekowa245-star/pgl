#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace gmod::addons {
enum class Source { local, workshop, cache, steamcmd, vrmod };
struct Entry {
    std::filesystem::path path;
    std::string name;
    std::string id;
    Source source;
    std::uintmax_t size;
    bool folder;
};

// A cached file can still exist while Steam is updating the game.
std::vector<Entry> list(const std::filesystem::path& game,
                        const std::filesystem::path& steamcmd = {});
std::vector<std::filesystem::path> vrmod_files(const std::filesystem::path& game);
bool needs_install(const Entry& entry);
const char* label(Source source);
} // namespace gmod::addons
