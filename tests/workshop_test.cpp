#include "gmod_finder.hpp"
#include "workshop.hpp"
#include "serost.hpp"
#include <cstdlib>
#include <iterator>
#include <fstream>
#include <iostream>
#include <random>
#include <string>

namespace fs = std::filesystem;
using namespace gmod::workshop;

// Тестовый процесс проверяет аргументы SteamCMD и имитирует ответы без сети.
int fake_client(int argc, char** argv) {
    if (argc != 10 || std::string(argv[1]) != "+force_install_dir" ||
        std::string(argv[3]) != "+login" || std::string(argv[4]) != "anonymous" ||
        std::string(argv[5]) != "+workshop_download_item" || std::string(argv[6]) != "4000" ||
        std::string(argv[8]) != "validate" || std::string(argv[9]) != "+quit") return 2;
    std::string id = argv[7];
    if (id == "2") return 1;
    if (id == "3") return 0;
    auto folder = fs::path(argv[2]) / "steamapps/workshop/content/4000" / id;
    fs::create_directories(folder);
    std::ofstream(folder / "addon.gma", std::ios::binary)
        << (id == "4" ? "bad!" : "GMAD") << std::string(64, '\0');
    if (id == "5") std::ofstream(folder / "second.gma") << "bad";
    return 0;
}

#define CHECK(expr) do { if (!(expr)) { std::cerr << #expr << '\n'; return 1; } } while (false)

int main(int argc, char** argv) {
    if (argc > 1) return fake_client(argc, argv);
    auto client = fs::absolute(argv[0]);
    // The launcher passes canonical paths to both the scanner and installer.
    // TEMP may use a short Windows name or point through a directory link.
    auto root = fs::canonical(fs::temp_directory_path()) / ("pgl test " + std::to_string(std::random_device{}()));
    CHECK(fs::create_directory(root));
    struct Cleanup {
        fs::path path;
        ~Cleanup() { fs::remove_all(path); }
    } cleanup{root};
#ifdef _WIN32
    CHECK(_wputenv_s(L"LOCALAPPDATA", root.c_str()) == 0);
#else
    CHECK(setenv("XDG_STATE_HOME", root.c_str(), 1) == 0);
#endif
    const auto game = root / ".local/share/Steam/steamapps/common/GarrysMod";
    fs::create_directories(game / "garrysmod");
    CHECK(!gmod::validate_selection(game));
    std::ofstream(game / "garrysmod/gameinfo.txt") << "test";
    CHECK(gmod::validate_selection(game) == fs::canonical(game));
    CHECK(gmod::validate_selection(game / "garrysmod") == fs::canonical(game));
    CHECK(gmod::find_in_folder(root / ".local/share/Steam") == fs::canonical(game));
#ifndef _WIN32
    CHECK(setenv("HOME", root.c_str(), 1) == 0);
    CHECK(gmod::find_installation() == fs::canonical(game));
#endif
    fs::remove_all(root / ".local");
    CHECK(install(root, client, "1").status == Status::invalid_game);
    fs::create_directory(root / "garrysmod");
    std::ofstream(root / "garrysmod/gameinfo.txt") << "test";
    for (auto item : {"", "0", "1 +quit", "../1", "18446744073709551616",
                      "https://example.com/?id=123"})
        CHECK(install(root, client, item).status == Status::invalid_item);
    CHECK(install(root, root / "missing", "1").status == Status::client_unavailable);
    for (auto id : {"2", "3"}) CHECK(install(root, client, id).status == Status::download_failed);
    for (auto id : {"4", "5"}) CHECK(install(root, client, id).status == Status::unsupported_content);
    auto addons = root / "garrysmod/addons";
    CHECK(fs::is_empty(addons / "gma"));
    auto result = install(root, client, "https://steamcommunity.com/sharedfiles/filedetails/?id=123&l=russian");
    CHECK(result.status == Status::installed);
    CHECK(fs::equivalent(result.file, addons / "gma/pgl_123.gma"));
    CHECK(fs::file_size(result.file) == 68);
    CHECK(install(root, client, "123").status == Status::already_installed);
    CHECK(item_id("https://steamcommunity.com/sharedfiles/filedetails/?l=ru&id=123#comments") == "123");
    CHECK(item_id("https://steamcommunity.com/workshop/filedetails/?id=123&id=456").empty());
    CHECK(item_id("https://steamcommunity.com.example.org/sharedfiles/filedetails/?id=42").empty());
    const auto gameRoot = root / "library/steamapps/common/GarrysMod";
    fs::create_directories(gameRoot / "garrysmod/addons");
    std::ofstream(gameRoot / "garrysmod/gameinfo.txt") << "test";
    for (auto file : {gameRoot / "garrysmod/addons/gma/pgl_123.gma",
                      gameRoot / "garrysmod/cache/workshop/123.gma",
                      root / "library/steamapps/workshop/content/4000/123/name.gma"}) {
        fs::create_directories(file.parent_path());
        std::ofstream(file) << "old";
        auto items = gmod::addons::list(gameRoot, client);
        CHECK(items.size() == 1);
        auto entry = items.front();
        auto forged = entry;
        forged.path = gameRoot / "garrysmod/gameinfo.txt";
        CHECK(remove_addon(gameRoot, client, forged).status == Status::filesystem_error);
        CHECK(update(gameRoot, root / "missing", entry).status == Status::client_unavailable);
        CHECK(fs::file_size(file) == 3);
        CHECK(update(gameRoot, client, entry).status == Status::updated);
        CHECK(fs::file_size(file) == 68);
        CHECK(remove_addon(gameRoot, client, entry).status == Status::filesystem_error);
        auto removed = remove_addon(gameRoot, client, gmod::addons::list(gameRoot, client).front());
        CHECK(removed.status == Status::removed && !fs::exists(file));
        CHECK(fs::file_size(removed.file) == 68);
        CHECK(gmod::addons::list(gameRoot, client).empty());
    }
    const auto bad = gameRoot / "garrysmod/addons/pgl_4.gma";
    CHECK(gmod::addons::list(root).size() == 1);
    auto cached = gameRoot / "garrysmod/cache/workshop/123.gma";
    fs::copy_file(result.file, cached);
    auto cacheItems = gmod::addons::list(gameRoot);
    CHECK(cacheItems.size() == 1 && gmod::addons::needs_install(cacheItems.front()));
    auto restored = install_cached(gameRoot, {}, cacheItems.front());
    CHECK(restored.status == Status::installed);
    CHECK(restored.file == gameRoot / "garrysmod/addons/gma/pgl_123.gma");
    CHECK(fs::file_size(restored.file) == 68 && !fs::equivalent(restored.file, cached));
    auto localItems = gmod::addons::list(gameRoot);
    CHECK(localItems.size() == 1 && !gmod::addons::needs_install(localItems.front()));
    CHECK(localItems.front().id == "123" && localItems.front().path == restored.file);
    CHECK(install(gameRoot, {}, "123").status == Status::already_installed);
    CHECK(remove_addon(gameRoot, client, localItems.front()).status == Status::removed);
    CHECK(fs::exists(cached));
    auto remaining = gmod::addons::list(gameRoot);
    CHECK(remaining.size() == 1 && remaining.front().path == cached);
    CHECK(gmod::addons::needs_install(remaining.front()));
    CHECK(remove_addon(gameRoot, client, localItems.front()).status == Status::filesystem_error);
    CHECK(fs::exists(cached));
    CHECK(remove_addon(gameRoot, client, remaining.front()).status == Status::removed);
    CHECK(gmod::addons::list(gameRoot).empty());
    std::ofstream(cached) << "corrupt";
    CHECK(install_cached(gameRoot, {}, gmod::addons::list(gameRoot).front()).status == Status::unsupported_content);
    CHECK(!fs::exists(restored.file));
    fs::remove(cached);
    std::ofstream(bad) << "old";
    CHECK(update(gameRoot, client, gmod::addons::list(gameRoot).front()).status == Status::unsupported_content);
    CHECK(fs::file_size(bad) == 3);
    const auto content = gameRoot / "garrysmod";
    fs::create_directories(content / "lua/bin");
    fs::create_directories(content / "bin");
    fs::create_directories(content / "data/vrmod");
    std::ofstream(content / "lua/bin/gmcl_vrmod_win64.dll") << "module";
    std::ofstream(content / "bin/gmcl_vrmod_xr_linux64.dll") << "module";
    std::ofstream(content / "data/vrmod/settings.txt") << "settings";
    std::ofstream(content / "lua/bin/other.dll") << "keep";
    CHECK(gmod::addons::vrmod_files(gameRoot).size() == 3);
    for (const auto& entry : gmod::addons::list(gameRoot)) {
        if (entry.source != gmod::addons::Source::vrmod) continue;
        auto backup = remove_addon(gameRoot, client, entry);
        CHECK(backup.status == Status::removed);
        CHECK(fs::exists(backup.file / "garrysmod/lua/bin/gmcl_vrmod_win64.dll"));
        CHECK(fs::exists(backup.file / "garrysmod/bin/gmcl_vrmod_xr_linux64.dll"));
        CHECK(fs::exists(backup.file / "garrysmod/data/vrmod/settings.txt"));
    }
    CHECK(gmod::addons::vrmod_files(gameRoot).empty());
    CHECK(fs::exists(content / "lua/bin/other.dll"));
    fs::remove_all(root / "library");
    std::ifstream input(log_path(), std::ios::binary);
    std::string log{std::istreambuf_iterator<char>(input), {}};
    const std::string art = serost;
    CHECK(log.find(art) == 0);
    CHECK(log.size() > 2 * art.size());
    CHECK(log.find(art, art.size()) == log.size() - art.size());
    CHECK(log.find(" | 2 | download_failed") < log.find(" | 123 | installed"));
    CHECK(log.find(" | 123 | installed") < log.find(" | 123 | already_installed"));
    CHECK(log.find(" | 123 | already_installed") != std::string::npos);
    for (auto& entry : fs::directory_iterator(root))
        CHECK(entry.path().filename() == "garrysmod" || entry.path() == log_path().parent_path());
}
