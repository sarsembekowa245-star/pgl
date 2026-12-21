#include "steamcmd.hpp"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <random>

namespace fs = std::filesystem;
using namespace gmod::steamcmd;
#define CHECK(expr) do { if (!(expr)) { std::cerr << #expr << '\n'; return 1; } } while (false)

int main() {
    auto root = fs::temp_directory_path() / ("pgl client " + std::to_string(std::random_device{}()));
    CHECK(fs::create_directory(root));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { fs::remove_all(dir); }
    } cleanup{root};
    const auto tools = root / "tools";
    fs::create_directory(tools);
    CHECK(setenv("HOME", root.c_str(), 1) == 0);
    CHECK(setenv("XDG_DATA_HOME", root.c_str(), 1) == 0);
    std::string path = tools.string() + ":" + std::getenv("PATH");
    CHECK(setenv("PATH", path.c_str(), 1) == 0);
    auto script = [](const fs::path& file, const char* text) {
        std::ofstream(file) << "#!/bin/sh\nset -eu\n" << text;
        fs::permissions(file, fs::perms::owner_all);
    };
    script(tools / "steamcmd", "exit 0");
    CHECK(find().path == tools / "steamcmd");
    CHECK(find(root / "absent").path == tools / "steamcmd");

    // Only the HTTP client is replaced. Extraction uses the real tar.
    script(tools / "curl", "exit 22");
    const auto dir = root / "pgl/steamcmd";
    CHECK(download().path.empty());
    CHECK(fs::is_empty(dir.parent_path()));
    script(tools / "curl", R"sh(
while [ "$1" != "--output" ]; do shift; done
[ "$3" = "https://steamcdn-a.akamaihd.net/client/installer/steamcmd_linux.tar.gz" ]
tar -czf "$2" -C "$HOME/package" .
)sh");
    const auto package = root / "package";
    fs::create_directory(package);
    std::ofstream(package / "steamcmd.sh") << "#!/bin/bash\nexit 0\n";
    CHECK(download().path.empty());
    CHECK(!fs::exists(dir));
    fs::create_directory(package / "linux32");
    std::ofstream(package / "linux32/steamcmd") << "test";
    auto installed = download();
    CHECK(installed.path == dir / "steamcmd.sh");
    CHECK(usable(installed.path) && usable(dir / "linux32/steamcmd"));
    CHECK(find().path == installed.path);
    CHECK(find(tools / "steamcmd").path == tools / "steamcmd");
    script(tools / "curl", "exit 22");
    CHECK(download().path == installed.path);
    fs::remove(installed.path);
    CHECK(download().path.empty());
    CHECK(fs::exists(dir / "linux32/steamcmd"));
}
