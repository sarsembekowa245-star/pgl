#include "addons.hpp"
#include <fstream>
#include <iostream>
#include <random>

namespace fs = std::filesystem;
using namespace gmod::addons;
#define CHECK(expr) do { if (!(expr)) { std::cerr << #expr << '\n'; return 1; } } while (false)

void archive(const fs::path& path, const char* name) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << "GMAD" << char(3) << std::string(16, '\0')
        << "dependency" << '\0' << '\0' << name << '\0';
}

int main() {
    auto root = fs::temp_directory_path() / ("pgl addons " + std::to_string(std::random_device{}()));
    CHECK(fs::create_directory(root));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { fs::remove_all(dir); }
    } cleanup{root};
    const auto apps = root / "steamapps";
    const auto game = apps / "common/GarrysMod";
    const auto local = game / "garrysmod/addons";
    const auto cache = game / "garrysmod/cache/workshop/160250458.gma";
    const auto workshop = apps / "workshop/content/4000/160250458/wire.GMA";
    const auto client = root / "tools/steamcmd.sh";
    CHECK(list(game).empty());
    archive(cache, "Wiremod");
    auto items = list(game);
    CHECK(items.size() == 1 && items.front().source == Source::cache);
    CHECK(items.front().id == "160250458" && items.front().name == "Wiremod");
    archive(workshop, "Wiremod");
    items = list(game);
    CHECK(items.size() == 1 && items.front().path == workshop);
    archive(local / "pgl_160250458.gma", "Wiremod");
    items = list(game);
    CHECK(items.size() == 1 && items.front().source == Source::local);
    fs::create_directory(local / "Folder");
    std::ofstream(local / "ignore.txt") << "ignored";
    std::ofstream(local / "empty.gma");
    archive(local / "custom.gma", "Custom");
    archive(client.parent_path() / "steamapps/workshop/content/4000/42/addon.gma", "SteamCMD item");
    items = list(game, client);
    CHECK(items.size() == 4 && items[0].name == "Custom" && items[1].folder);
    CHECK(items[2].id == "42" && items[2].source == Source::steamcmd);
    fs::remove_all(local);
    fs::remove(workshop);
    items = list(game);
    CHECK(items.size() == 1 && items[0].path == cache);
}
