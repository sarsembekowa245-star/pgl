#include "workshop_browser.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#include <thread>

#define CHECK(expr) do { if (!(expr)) { std::cerr << #expr << '\n'; return 1; } } while (false)

int main() {
    namespace fs = std::filesystem;
    auto root = fs::temp_directory_path() / ("pgl web " + std::to_string(std::random_device{}()));
    CHECK(fs::create_directory(root));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { fs::remove_all(dir); }
    } cleanup{root};
    CHECK(setenv("PGL_FONT_DIR", (root / "fonts").c_str(), 1) == 0);
    WorkshopBrowser browser;
    CHECK(!browser.start(123) && browser.failed);
    auto helper = root / "pgl_web";
    std::ofstream(helper) << R"(#!/bin/sh
[ "$1" = 123 ] || exit 1
read -r line
[ "$line" = '10 30 900 600' ] || exit 2
printf 'INSTALL bad\nINSTALL 42 +quit\nINSTALL 160250458\n'
read -r line
[ "$line" = '0 0 0 0' ] || exit 3
)";
    fs::permissions(helper, fs::perms::owner_all);
    CHECK(browser.start(123) && !browser.failed);
    browser.position(10,30,900,600);
    std::string id;
    for (int i = 0; i < 200 && id.empty(); ++i) {
        id = browser.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(id == "160250458");
    browser.position(0,0,0,0);
    for (int i = 0; i < 200 && browser.running(); ++i) {
        browser.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(!browser.running());
}
