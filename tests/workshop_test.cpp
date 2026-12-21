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
    auto root = fs::temp_directory_path() / ("pgl test " + std::to_string(std::random_device{}()));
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
    CHECK(fs::is_empty(addons));
    auto result = install(root, client, "https://steamcommunity.com/sharedfiles/filedetails/?id=123&l=russian");
    CHECK(result.status == Status::installed);
    CHECK(fs::equivalent(result.file, addons / "pgl_123.gma"));
    CHECK(fs::file_size(result.file) == 68);
    CHECK(install(root, client, "123").status == Status::already_installed);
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
