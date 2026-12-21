// PGL Launcher - desktop interface for the Garry's Mod launcher backend.
//
// Windows: Win32 entry point, borderless ImGui UI on top of GLFW/OpenGL.
// Linux:   normal main(), same UI, native folder paths.

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <exception>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include "gmod_finder.hpp"
#include "game_launch.hpp"
#include "workshop.hpp"
#include "workshop_browser.hpp"
#ifdef _WIN32
extern "C" HWND glfwGetWin32Window(GLFWwindow*);
#else
extern "C" unsigned long glfwGetX11Window(GLFWwindow*);
#endif
#include "addons.hpp"
#include "serost.hpp"
#include "steamcmd.hpp"

namespace fs = std::filesystem;

// ------------------------------------------------------------------ colors

namespace ui {
const ImVec4 Text(0.914f, 0.925f, 0.945f, 1.0f);
const ImVec4 Muted(0.600f, 0.631f, 0.678f, 1.0f);
const ImVec4 Dim(0.420f, 0.455f, 0.506f, 1.0f);
const ImVec4 Accent(0.184f, 0.506f, 0.969f, 1.0f);
const ImVec4 Green(0.404f, 0.788f, 0.541f, 1.0f);
const ImVec4 Red(0.890f, 0.337f, 0.310f, 1.0f);

const ImU32 AccentU = IM_COL32(47, 129, 247, 255);
const ImU32 GreenU = IM_COL32(103, 201, 138, 255);
const ImU32 RedU = IM_COL32(227, 86, 79, 255);
const ImU32 MutedU = IM_COL32(153, 161, 173, 255);
const ImU32 DimU = IM_COL32(107, 116, 129, 255);
const ImU32 TextU = IM_COL32(233, 236, 241, 255);
const ImU32 PanelU = IM_COL32(20, 23, 28, 255);
const ImU32 Panel2U = IM_COL32(27, 31, 38, 255);
const ImU32 LineU = IM_COL32(40, 45, 54, 255);
const ImU32 BgU = IM_COL32(12, 14, 17, 255);
const ImU32 SidebarU = IM_COL32(14, 16, 19, 255);
const ImU32 TitleU = IM_COL32(10, 12, 15, 255);
} // namespace ui

// ------------------------------------------------------------------ background task

template <typename T>
class BackgroundTask {
public:
    BackgroundTask() = default;
    BackgroundTask(const BackgroundTask&) = delete;
    BackgroundTask& operator=(const BackgroundTask&) = delete;

    ~BackgroundTask() {
        if (thread_.joinable()) thread_.detach();
    }

    void Start(std::function<T()> fn) {
        if (thread_.joinable()) thread_.join();
        auto state = std::make_shared<State>();
        state_ = state;
        try {
            thread_ = std::thread([state, fn = std::move(fn)]() mutable {
                try {
                    state->result = fn();
                } catch (...) {
                    state->error = std::current_exception();
                }
                state->done.store(true);
            });
        } catch (...) {
            state->error = std::current_exception();
            state->done.store(true);
        }
    }

    bool Poll(T& out, bool& active) {
        if (!state_ || !state_->done.load()) return false;
        active = false;
        if (thread_.joinable()) thread_.join();
        auto state = std::move(state_);
        if (state->error) std::rethrow_exception(state->error);
        out = std::move(*state->result);
        return true;
    }

private:
    struct State {
        std::exception_ptr error;
        std::optional<T> result;
        std::atomic<bool> done{false};
    };

    std::shared_ptr<State> state_;
    std::thread thread_;
};

// ------------------------------------------------------------------ app state

using AddonEntry = gmod::addons::Entry;

struct AppState {
    fs::path gameRoot;
    fs::path lastGameRoot; // Retain the addon location during a Steam update.
    fs::path steamcmd;

    int tab = 0;
    std::string status;
    bool statusError = false;

    bool searching = false;
    bool ignoreSearch = false;
    BackgroundTask<std::optional<fs::path>> searchTask;

    bool installOpen = false;
    bool focusFolderInput = false;
    std::string installError;
    char folderInput[1024] = {};

    bool folderBrowserOpen = false;
    bool focusBrowser = false;
    fs::path browserPath;

    bool installing = false;
    BackgroundTask<gmod::workshop::Result> installTask;
    char workshopItem[512] = {};
    char steamcmdInput[4096] = {};
    BackgroundTask<gmod::steamcmd::Result> clientTask;
    bool findingClient = false;
    bool downloadingClient = false;
    std::string clientStatus;
    bool clientError = false;

    char launchOptions[256] = "-dxlevel 95 -console";
    bool useSteam = false;
#ifndef _WIN32
    pid_t gamePid = -1;
#endif
    bool minimizeOnLaunch = true;

    std::vector<AddonEntry> addons;
    BackgroundTask<std::vector<AddonEntry>> scanTask;
    bool scanning = false;
    bool addonsDirty = true;
    bool showDownloads = false;
    std::size_t downloaded = 0;
    std::uintmax_t installedBytes = 0;
#ifndef _WIN32
    std::vector<pid_t> openers;
#endif
};

static AppState g;
static WorkshopBrowser browser;
static bool showManual = false;
static std::optional<AddonEntry> pendingAction;
static bool confirmUpdate = false;
static GLFWwindow* g_window = nullptr;

static ImFont* g_font = nullptr;
static ImFont* g_fontBold = nullptr;
static ImFont* g_fontSmall = nullptr;
static ImFont* g_fontMono = nullptr;
static ImFont* g_logoFont = nullptr;
static ImFont* g_fontTitle = nullptr;

// ------------------------------------------------------------------ helpers

static std::string U8(const fs::path& path) {
    return path.u8string();
}

static fs::path FromU8(const char* text) {
    return fs::u8path(text);
}

static std::string Trim(std::string text) {
    const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
    text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
    text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
    return text;
}

static std::string HumanSize(std::uintmax_t bytes) {
    char buffer[64];
    if (bytes >= 1024ull * 1024ull * 1024ull) {
        std::snprintf(buffer, sizeof(buffer), "%.1f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ull * 1024ull) {
        std::snprintf(buffer, sizeof(buffer), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ull) {
        std::snprintf(buffer, sizeof(buffer), "%.1f KB", (double)bytes / 1024.0);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%llu B", (unsigned long long)bytes);
    }
    return buffer;
}

static void SetStatus(std::string text, bool error = false) {
    g.status = std::move(text);
    g.statusError = error;
}

static fs::path ConfigPath() {
#ifdef _WIN32
    if (const char* appdata = std::getenv("APPDATA")) {
        return fs::u8path(appdata) / "PGL" / "config.ini";
    }
#else
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME")) {
        return fs::u8path(xdg) / "pgl" / "config.ini";
    }
    if (const char* home = std::getenv("HOME")) {
        return fs::u8path(home) / ".config" / "pgl" / "config.ini";
    }
#endif
    return {};
}

static void SaveConfig() {
    const fs::path path = ConfigPath();
    if (path.empty()) return;
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return;
    out << "useSteam=" << g.useSteam << "\n"
        << "minimize=" << g.minimizeOnLaunch << "\n"
        << "options=" << g.launchOptions << "\n";
    out << "game=" << U8(g.gameRoot.empty() ? g.lastGameRoot : g.gameRoot) << "\n";
    out << "steamcmd=" << U8(g.steamcmd) << "\n";
}

static void CopyToBuffer(char* buffer, std::size_t size, const std::string& text) {
    if (size == 0) return;
    const std::size_t count = std::min(size - 1, text.size());
    std::memcpy(buffer, text.data(), count);
    buffer[count] = '\0';
}

static void LoadConfig() {
    const fs::path path = ConfigPath();
    if (path.empty()) return;

    std::ifstream in(path, std::ios::binary);
    if (!in) return;

    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (key == "useSteam") g.useSteam = value == "1";
        else if (key == "minimize") g.minimizeOnLaunch = value == "1";
        else if (key == "options") CopyToBuffer(g.launchOptions, sizeof(g.launchOptions), value);
        else if (key == "game") {
            g.gameRoot = fs::u8path(value);
        } else if (key == "steamcmd") {
            g.steamcmd = fs::u8path(value);
            CopyToBuffer(g.steamcmdInput, sizeof(g.steamcmdInput), value);
        }
    }

    if (!g.gameRoot.empty()) {
        if (auto valid = gmod::validate_selection(g.gameRoot)) {
            g.gameRoot = *valid;
        } else {
            g.lastGameRoot = g.gameRoot;
            g.gameRoot.clear();
        }
    }
}

static bool OpenPath(const fs::path& path) {
    if (path.empty()) {
        SetStatus("Select a folder first.", true);
        return false;
    }
#ifdef _WIN32
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", path.c_str(), nullptr,
                                               nullptr, SW_SHOWNORMAL)) > 32) return true;
#else
    std::string target = path.string();
    char opener[] = "xdg-open";
    char* args[] = {opener, target.data(), nullptr};
    pid_t pid;
    if (posix_spawnp(&pid, opener, nullptr, nullptr, args, environ) == 0) {
        g.openers.push_back(pid);
        return true;
    }
#endif
    SetStatus("Could not open " + U8(path), true);
    return false;
}

static bool OpenUrl(const char* url) {
    return OpenPath(fs::u8path(url));
}

static void LaunchGame() {
    if (g.gameRoot.empty()) {
        SetStatus("Select the Garry's Mod folder first.", true);
        return;
    }
    SaveConfig();
    if (g.useSteam) {
        if (!OpenUrl("steam://rungameid/4000")) return;
        SetStatus("Launch request sent to Steam.");
    } else {
#ifndef _WIN32
        if (g.gamePid > 0) {
            SetStatus("The game process is already running.", true);
            return;
        }
#endif
        const auto result = gmod::launch::direct(g.gameRoot, g.launchOptions);
        SetStatus(result.message, !result.ok);
        if (!result.ok) return;
#ifndef _WIN32
        g.gamePid = result.pid;
#endif
    }
    if (g.minimizeOnLaunch) glfwIconifyWindow(g_window);
}

// ------------------------------------------------------------------ work

static void SetAddons(std::vector<AddonEntry> items) {
    const bool firstScan = g.addons.empty();
    g.addons = std::move(items);
    g.downloaded = 0;
    g.installedBytes = 0;
    for (const auto& entry : g.addons) {
        if (gmod::addons::needs_install(entry)) ++g.downloaded;
        else g.installedBytes += entry.size;
    }
    if (firstScan || !g.downloaded)
        g.showDownloads = g.downloaded && g.downloaded == g.addons.size();
}

static void RefreshAddons(bool background = false) {
    if (g.scanning || g.installing) return;
    g.addonsDirty = false;
    if (!g.gameRoot.empty() && !gmod::validate_selection(g.gameRoot)) {
        g.lastGameRoot = g.gameRoot;
        g.gameRoot.clear();
    }
    if (g.gameRoot.empty() && !g.lastGameRoot.empty()) {
        if (auto valid = gmod::validate_selection(g.lastGameRoot)) g.gameRoot = *valid;
    }
    const auto& root = g.gameRoot.empty() ? g.lastGameRoot : g.gameRoot;
    if (!background) {
        SetAddons(gmod::addons::list(root, g.steamcmd));
        return;
    }
    g.scanTask.Start([root, client = g.steamcmd] { return gmod::addons::list(root, client); });
    g.scanning = true;
}

static void StartSearch() {
    if (g.searching || g.installing) return;
    g.ignoreSearch = false;
    g.searching = true;
    g.searchTask.Start([] { return gmod::find_installation(); });
}

static void OpenInstallDialog(bool missing) {
    g.installOpen = true;
    g.focusFolderInput = true;
    g.installError.clear();
    if (!missing && !g.gameRoot.empty()) {
        CopyToBuffer(g.folderInput, sizeof(g.folderInput), U8(g.gameRoot));
    } else {
        g.folderInput[0] = '\0';
    }
}

static void SubmitFolder() {
    const std::string raw = Trim(g.folderInput);
    if (raw.empty()) {
        g.installError = "Enter a folder path.";
        return;
    }

    const fs::path folder = FromU8(raw.c_str());
    auto valid = gmod::validate_selection(folder);
    if (!valid) {
        g.installError = "Missing garrysmod/gameinfo.txt. Choose the game folder or its garrysmod subfolder.";
        return;
    }

    g.ignoreSearch = true;
    if (g.gameRoot != *valid) SetAddons({});
    g.gameRoot = *valid;
    g.installOpen = false;
    g.installError.clear();
    SetStatus("Installation found: " + U8(g.gameRoot));
    SaveConfig();
    g.addonsDirty = true;
}

static void OpenFolderBrowser() {
    g.folderBrowserOpen = true;
    g.focusBrowser = true;
    g.installOpen = false;
    fs::path path;
    if (g.folderInput[0] != '\0') {
        path = FromU8(g.folderInput);
    } else if (!g.gameRoot.empty()) {
        path = g.gameRoot;
    } else {
        path = fs::current_path();
    }

    std::error_code ec;
    if (!fs::is_directory(path, ec)) path = fs::current_path();
    g.browserPath = path;
}

static bool ClientBusy() {
    return g.findingClient || g.downloadingClient;
}

static void StartClientTask(bool download, bool startup = false) {
    if (ClientBusy() || g.installing) return;
    g.downloadingClient = download;
    g.findingClient = !download;
    const auto preferred = startup ? g.steamcmd : fs::path{};
    g.clientTask.Start([download, preferred] {
        try {
            return download ? gmod::steamcmd::download() : gmod::steamcmd::find(preferred);
        } catch (const std::exception& e) {
            return gmod::steamcmd::Result{{}, e.what()};
        }
    });
}

static void StartInstall(const AddonEntry* update = nullptr) {
    if (g.installing || ClientBusy()) {
        SetStatus("Wait for the current operation to finish, then press Install.", true);
        return;
    }
    if (g.gameRoot.empty()) {
        SetStatus("Select the Garry's Mod folder first.", true);
        return;
    }

    const std::string item = update ? update->id : Trim(g.workshopItem);
    auto id = gmod::workshop::item_id(item);
    if (id.empty()) {
        SetStatus("Enter a numeric Workshop ID or a sharedfiles link.", true);
        return;
    }

    const std::string steamcmd = Trim(g.steamcmdInput);
    if (!gmod::steamcmd::usable(fs::u8path(steamcmd))) {
        SetStatus("Choose a SteamCMD executable or click Download SteamCMD.", true);
        return;
    }

    g.steamcmd = FromU8(steamcmd.c_str());
    SaveConfig();
    g.installing = true;
    SetStatus((update ? "Updating Workshop item " : "Installing Workshop item ") + id + "...");

    const fs::path game = g.gameRoot;
    const fs::path client = g.steamcmd;
    if (update) {
        g.installTask.Start([game, client, entry = *update] {
            return gmod::workshop::update(game, client, entry);
        });
        return;
    }
    g.installTask.Start([game, client, item] {
        return gmod::workshop::install(game, client, item);
    });
}

static void PollBackgroundWork(bool saveSearch = true) try {
    auto clicked = browser.poll();
    if (!clicked.empty() && browser.visible &&
        gmod::workshop::item_id(clicked) == clicked) {
        CopyToBuffer(g.workshopItem, sizeof(g.workshopItem), clicked);
        showManual = true;
        StartInstall();
    }
    if (ClientBusy()) {
        gmod::steamcmd::Result result;
        if (g.clientTask.Poll(result, g.findingClient ? g.findingClient : g.downloadingClient)) {
            if (!result.path.empty()) {
                const bool changed = result.path != g.steamcmd;
                g.steamcmd = result.path;
                CopyToBuffer(g.steamcmdInput, sizeof(g.steamcmdInput), U8(result.path));
                if (changed) { SaveConfig(); g.addonsDirty = true; }
            }
            g.clientStatus = result.message;
            g.clientError = result.path.empty();
        }
    }
#ifndef _WIN32
    for (auto it = g.openers.begin(); it != g.openers.end();) {
        int status = 0;
        const auto done = waitpid(*it, &status, WNOHANG);
        if (done == 0 || (done < 0 && errno == EINTR)) { ++it; continue; }
        it = g.openers.erase(it);
        if (done > 0 && (!WIFEXITED(status) || WEXITSTATUS(status) != 0)) {
            SetStatus("Could not open the link or folder. Check the default application.", true);
            if (g_window && glfwGetWindowAttrib(g_window, GLFW_ICONIFIED)) glfwRestoreWindow(g_window);
        }
    }
    if (g.gamePid > 0) {
        int status = 0;
        const auto done = waitpid(g.gamePid, &status, WNOHANG);
        if (done == g.gamePid || (done < 0 && errno == ECHILD)) {
            g.gamePid = -1;
            g.addonsDirty = true;
            const bool failed = !WIFEXITED(status) || WEXITSTATUS(status) != 0;
            if (g.minimizeOnLaunch && g_window) glfwRestoreWindow(g_window);
            SetStatus(failed ? "Game process failed. Check the game files or try Steam." : "Game process exited.", failed);
        }
    }
#endif
    if (g.searching) {
        std::optional<fs::path> result;
        if (g.searchTask.Poll(result, g.searching) && !g.ignoreSearch) {
            if (result && !result->empty()) {
                if (g.gameRoot != *result) SetAddons({});
                g.gameRoot = *result;
                g.addonsDirty = true;
                SetStatus("Garry's Mod found: " + U8(g.gameRoot));
                if (saveSearch) SaveConfig();
            } else if (g.gameRoot.empty() && !g.installOpen && !g.folderBrowserOpen && !pendingAction) {
                if (g.addons.empty()) {
                    SetStatus("Game not found. Select your game folder.", true);
                    OpenInstallDialog(true);
                } else {
                    SetStatus("Game installation incomplete. Downloaded addons are still listed in Addons.");
                }
            }
        }
    }

    if (g.installing) {
        gmod::workshop::Result result{};
        if (g.installTask.Poll(result, g.installing)) {
            switch (result.status) {
                case gmod::workshop::Status::updated:
                    SetStatus("Updated: " + U8(result.file.filename()));
                    g.addonsDirty = true;
                    break;
                case gmod::workshop::Status::removed:
                    SetStatus("Moved to: " + U8(result.file));
                    g.addonsDirty = true;
                    break;
                case gmod::workshop::Status::installed:
                    g.showDownloads = false;
                    SetStatus("Installed in addons/gma. Restart the game: " + U8(result.file.filename()));
                    g.addonsDirty = true;
                    break;
                case gmod::workshop::Status::already_installed:
                    SetStatus("Already installed: " + U8(result.file.filename()));
                    g.addonsDirty = true;
                    break;
                case gmod::workshop::Status::invalid_item:
                    SetStatus("Enter a numeric Workshop ID or a sharedfiles link.", true);
                    break;
                case gmod::workshop::Status::invalid_game:
                    SetStatus("Game folder is invalid. Select the Garry's Mod root folder.", true);
                    break;
                case gmod::workshop::Status::client_unavailable:
                    SetStatus("Choose a SteamCMD executable or click Download SteamCMD.", true);
                    break;
                case gmod::workshop::Status::download_failed:
                    SetStatus("Download failed. Check the network and Workshop availability.", true);
                    break;
                case gmod::workshop::Status::unsupported_content:
                    SetStatus("Unsupported content: a single GMA archive is required.", true);
                    break;
                case gmod::workshop::Status::filesystem_error:
                    SetStatus("File system error. Check free space and write permissions.", true);
                    break;
            }
        }
    }
    if (g.scanning) {
        std::vector<AddonEntry> items;
        if (g.scanTask.Poll(items, g.scanning) && !g.addonsDirty) {
            if (g.installing) g.addonsDirty = true;
            else SetAddons(std::move(items));
        }
    }
} catch (const std::exception& e) {
    SetStatus(std::string("Operation failed: ") + e.what(), true);
} catch (...) {
    SetStatus("Operation failed. Please try again.", true);
}

// ------------------------------------------------------------------ fonts and style

static void LoadFonts() {
    ImGuiIO& io = ImGui::GetIO();
#ifdef _WIN32
    const fs::path regular = "C:/Windows/Fonts/segoeui.ttf";
    const fs::path bold = "C:/Windows/Fonts/seguisb.ttf";
    const fs::path mono = "C:/Windows/Fonts/consola.ttf";
#else
    std::error_code ec;
    auto fonts = fs::read_symlink("/proc/self/exe", ec).parent_path() / "fonts";
    if (const char* bundled = std::getenv("PGL_FONT_DIR")) fonts = bundled;
    if (!fs::exists(fonts / "LiberationSans-Regular.ttf")) fonts = "assets/fonts";
    const auto regular = fonts / "LiberationSans-Regular.ttf";
    const auto bold = fonts / "LiberationSans-Bold.ttf";
    const auto mono = regular;
#endif
    auto load = [&](const fs::path& path, float size) -> ImFont* {
        if (!fs::is_regular_file(path)) return nullptr;
        return io.Fonts->AddFontFromFileTTF(path.u8string().c_str(), size, nullptr,
                                            io.Fonts->GetGlyphRangesCyrillic());
    };
    g_font = load(regular, 18);
    g_fontBold = load(bold, 18);
    g_fontSmall = load(regular, 15);
    g_fontMono = load(mono, 16);
    g_fontTitle = load(bold, 25);
    g_logoFont = load(bold, 48);

    ImFont* fallback = nullptr;
    const auto resolve = [&](ImFont*& font) {
        if (font) return;
        if (!fallback) fallback = io.Fonts->AddFontDefault();
        font = fallback;
    };
    resolve(g_font);
    resolve(g_fontBold);
    resolve(g_fontSmall);
    resolve(g_fontMono);
    resolve(g_fontTitle);
    resolve(g_logoFont);
    io.FontDefault = g_font;
}

static void SetupStyle() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(0, 0);
    style.FramePadding = ImVec2(10, 6);
    style.ItemSpacing = ImVec2(8, 8);
    style.ItemInnerSpacing = ImVec2(6, 6);
    style.ScrollbarSize = 10;
    style.WindowRounding = 0;
    style.ChildRounding = 0;
    style.FrameRounding = 0;
    style.PopupRounding = 0;
    style.ScrollbarRounding = 0;
    style.GrabRounding = 0;
    style.TabRounding = 0;
    style.WindowBorderSize = 0;
    style.ChildBorderSize = 1;
    style.FrameBorderSize = 1;
    style.PopupBorderSize = 1;

    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = ui::Text;
    c[ImGuiCol_TextDisabled] = ui::Dim;
    c[ImGuiCol_WindowBg] = ImVec4(0.047f, 0.055f, 0.067f, 1.0f);
    c[ImGuiCol_ChildBg] = ImVec4(0.078f, 0.090f, 0.110f, 1.0f);
    c[ImGuiCol_PopupBg] = ImVec4(0.078f, 0.090f, 0.110f, 1.0f);
    c[ImGuiCol_Border] = ImVec4(0.157f, 0.176f, 0.212f, 1.0f);
    c[ImGuiCol_FrameBg] = ImVec4(0.059f, 0.067f, 0.082f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.090f, 0.102f, 0.125f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.110f, 0.125f, 0.153f, 1.0f);
    c[ImGuiCol_TitleBg] = ImVec4(0.039f, 0.047f, 0.059f, 1.0f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.039f, 0.047f, 0.059f, 1.0f);
    c[ImGuiCol_MenuBarBg] = ImVec4(0.039f, 0.047f, 0.059f, 1.0f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.039f, 0.047f, 0.059f, 1.0f);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(0.149f, 0.169f, 0.200f, 1.0f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.204f, 0.227f, 0.271f, 1.0f);
    c[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.251f, 0.278f, 0.329f, 1.0f);
    c[ImGuiCol_CheckMark] = ui::Accent;
    c[ImGuiCol_SliderGrab] = ui::Accent;
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.357f, 0.616f, 1.0f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.106f, 0.122f, 0.149f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.149f, 0.169f, 0.200f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.184f, 0.208f, 0.243f, 1.0f);
    c[ImGuiCol_Header] = ImVec4(0.106f, 0.122f, 0.149f, 1.0f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.149f, 0.169f, 0.200f, 1.0f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.184f, 0.208f, 0.243f, 1.0f);
    c[ImGuiCol_Separator] = ImVec4(0.118f, 0.137f, 0.165f, 1.0f);
    c[ImGuiCol_SeparatorHovered] = ui::Accent;
    c[ImGuiCol_SeparatorActive] = ui::Accent;
    c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Tab] = ImVec4(0.078f, 0.090f, 0.110f, 1.0f);
    c[ImGuiCol_TabHovered] = ImVec4(0.157f, 0.176f, 0.212f, 1.0f);
    c[ImGuiCol_TabSelected] = ImVec4(0.106f, 0.122f, 0.149f, 1.0f);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.067f, 0.078f, 0.098f, 1.0f);
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.012f);
    c[ImGuiCol_PlotHistogram] = ui::Accent;
    c[ImGuiCol_NavHighlight] = ui::Accent;
}

// ------------------------------------------------------------------ widgets

static void TextMuted(const char* text) { ImGui::TextColored(ui::Muted, "%s", text); }
static void TextDim(const char* text) { ImGui::TextColored(ui::Dim, "%s", text); }

static bool PrimaryButton(const char* label, const ImVec2& size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, ui::Accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.357f, 0.616f, 1.0f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.145f, 0.420f, 0.850f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return pressed;
}

static bool BeginPanel(const char* id, const ImVec2& size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.078f, 0.090f, 0.110f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 12));
    return ImGui::BeginChild(id, size, ImGuiChildFlags_Borders);
}

static void EndPanel() {
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

static void PanelTitle(const char* title) {
    ImGui::PushFont(g_fontBold);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
}

static void Tag(const char* text, ImU32 color) {
    ImGui::PushFont(g_fontSmall);
    const ImVec2 textSize = ImGui::CalcTextSize(text);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 size(textSize.x + 12.0f, textSize.y + 6.0f);
    ImGui::Dummy(size);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 border = (color & 0x00FFFFFFu) | (0x55u << 24);
    const ImU32 fill = (color & 0x00FFFFFFu) | (0x16u << 24);
    draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), fill);
    draw->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), border);
    draw->AddText(ImVec2(pos.x + 6.0f, pos.y + 3.0f), color, text);
    ImGui::PopFont();
}

static void KV(const char* label, const std::string& value) {
    ImGui::TextColored(ui::Muted, "%s", label);
    ImGui::SameLine();
    const float valueWidth = ImGui::CalcTextSize(value.c_str()).x;
    const float target = ImGui::GetWindowContentRegionMax().x - valueWidth;
    if (target > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(target);
    ImGui::TextUnformatted(value.c_str());
}

static void DrawNavIcon(ImDrawList* draw, const ImVec2& center, int type, ImU32 color) {
    const ImVec2 c = center;
    switch (type) {
        case 0: // play
            draw->AddTriangleFilled(ImVec2(c.x - 4, c.y - 6), ImVec2(c.x - 4, c.y + 6),
                                   ImVec2(c.x + 6, c.y), color);
            break;
        case 1: // layers
            for (int i = -1; i <= 1; ++i) {
                const float y = c.y + (float)i * 4.0f;
                draw->AddLine(ImVec2(c.x - 7, y), ImVec2(c.x, y - 4), color, 1.5f);
                draw->AddLine(ImVec2(c.x, y - 4), ImVec2(c.x + 7, y), color, 1.5f);
            }
            break;
        case 2: // grid
            for (int row = 0; row < 2; ++row)
                for (int col = 0; col < 2; ++col)
                    draw->AddRect(ImVec2(c.x - 7 + col * 8, c.y - 7 + row * 8),
                                  ImVec2(c.x - 2 + col * 8, c.y - 2 + row * 8), color);
            break;
        case 3: // sliders
            draw->AddLine(ImVec2(c.x - 7, c.y - 5), ImVec2(c.x + 7, c.y - 5), color, 1.5f);
            draw->AddLine(ImVec2(c.x - 7, c.y), ImVec2(c.x + 7, c.y), color, 1.5f);
            draw->AddLine(ImVec2(c.x - 7, c.y + 5), ImVec2(c.x + 7, c.y + 5), color, 1.5f);
            draw->AddCircleFilled(ImVec2(c.x - 2, c.y - 5), 2.0f, color);
            draw->AddCircleFilled(ImVec2(c.x + 3, c.y), 2.0f, color);
            draw->AddCircleFilled(ImVec2(c.x - 4, c.y + 5), 2.0f, color);
            break;
        default: // info
            draw->AddCircle(c, 7.0f, color, 20, 1.5f);
            draw->AddCircleFilled(ImVec2(c.x, c.y - 3), 1.2f, color);
            draw->AddLine(ImVec2(c.x, c.y), ImVec2(c.x, c.y + 4), color, 1.5f);
            break;
    }
}

static bool NavItem(const char* label, int index, int icon) {
    ImGui::PushID(index);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 size(ImGui::GetContentRegionAvail().x, 34.0f);
    const bool pressed = ImGui::InvisibleButton("##nav", size);
    const bool hovered = ImGui::IsItemHovered();

    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (g.tab == index) {
        draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(26, 29, 34, 255));
        draw->AddRectFilled(pos, ImVec2(pos.x + 2, pos.y + size.y), ui::AccentU);
    } else if (hovered) {
        draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(255, 255, 255, 8));
    }

    DrawNavIcon(draw, ImVec2(pos.x + 17, pos.y + 17), icon,
                g.tab == index ? ui::AccentU : ui::MutedU);
    draw->AddText(ImVec2(pos.x + 32, pos.y + 9),
                  g.tab == index ? ui::TextU : ui::MutedU, label);

    ImGui::PopID();
    if (pressed) g.tab = index;
    return pressed;
}

// ------------------------------------------------------------------ dialog

static void DrawFolderBrowser() {
    ImGui::PushFont(g_fontTitle);
    ImGui::TextUnformatted("Choose a folder");
    ImGui::PopFont();

    ImGui::TextColored(ui::Muted, "%s", U8(g.browserPath).c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", U8(g.browserPath).c_str());

    if (ImGui::Button("Refresh")) g.focusBrowser = true;
    ImGui::SameLine();
    if (ImGui::Button("Up")) {
        const fs::path parent = g.browserPath.parent_path();
        if (!parent.empty() && parent != g.browserPath) g.browserPath = parent;
    }
    ImGui::SameLine();
    if (ImGui::Button("Use current folder")) {
        CopyToBuffer(g.folderInput, sizeof(g.folderInput), U8(g.browserPath));
        g.folderBrowserOpen = false;
        g.installOpen = true;
        g.focusFolderInput = true;
    }

    ImGui::Separator();
    ImGui::TextDisabled("Double-click a folder to open it.");

    ImGui::BeginChild("##dirs", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()), ImGuiChildFlags_Borders);
    static fs::path lastPath;
    static std::vector<fs::path> dirs;
    static std::error_code ec;
    if (g.focusBrowser || lastPath != g.browserPath) {
        g.focusBrowser = false;
        lastPath = g.browserPath;
        dirs.clear();
        ImGui::SetScrollY(0);
        fs::directory_iterator it(g.browserPath, ec);
        for (fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
            std::error_code entryEc;
            if (it->is_directory(entryEc)) dirs.push_back(it->path());
        }
        std::sort(dirs.begin(), dirs.end());
    }
    if (ec) ImGui::TextColored(ui::Red, "Cannot read this folder.");
    else if (dirs.empty()) {
        ImGui::TextColored(ui::Dim, "No subfolders.");
    }
    for (const fs::path& dir : dirs) {
        std::string name = dir.filename().u8string();
        if (name.empty()) name = dir.u8string();
        const std::string id = name + "##" + dir.u8string();
        if (ImGui::Selectable(id.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick)) {
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) g.browserPath = dir;
        }
    }
    ImGui::EndChild();

    if (ImGui::Button("Cancel", ImVec2(90, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        g.folderBrowserOpen = false;
        g.installOpen = true;
        g.focusFolderInput = true;
    }

}

static void DrawInstallDialog() {
    ImGui::PushFont(g_fontTitle);
    ImGui::TextUnformatted("Select Garry's Mod folder");
    ImGui::PopFont();
    ImGui::SameLine(ImGui::GetWindowWidth() - 44.0f);
    if (ImGui::Button("x##close_install", ImVec2(24, 24))) {
        g.installOpen = false;
        g.installError.clear();
    }

    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextColored(ui::Muted,
                       "Choose the game root folder or "
                       "its garrysmod subfolder.");
    ImGui::PopTextWrapPos();

    ImGui::Separator();
    ImGui::TextColored(ui::Muted, "Game folder");

    ImGui::SetNextItemWidth(-110.0f);
    if (g.focusFolderInput) {
        ImGui::SetKeyboardFocusHere();
        g.focusFolderInput = false;
    }
    const bool submit = ImGui::InputTextWithHint("##folder", "Path to GarrysMod",
                            g.folderInput, sizeof(g.folderInput), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Browse...", ImVec2(100, 0))) OpenFolderBrowser();

    TextDim("Looking for garrysmod/gameinfo.txt");

    if (!g.installError.empty()) {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, ui::Red);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(g.installError.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }

    ImGui::Spacing();
    ImGui::Separator();

    const float buttonsWidth = 180.0f + ImGui::GetStyle().ItemSpacing.x + ImGui::GetStyle().WindowPadding.x;
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - buttonsWidth);
    if (ImGui::Button("Cancel", ImVec2(90, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        g.installOpen = false;
        g.installError.clear();
    }
    ImGui::SameLine();
    if (PrimaryButton("Continue", ImVec2(90, 0)) || submit) SubmitFolder();
}

static void DrawFolderDialog() {
    if (!g.installOpen && !g.folderBrowserOpen) return;
    constexpr auto id = "##folder_dialog";
    if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
    const auto size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(size.x * 0.5f, size.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(g.folderBrowserOpen ? ImVec2(640, 480) : ImVec2(560, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20, 18));
    if (ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        if (g.folderBrowserOpen) DrawFolderBrowser();
        else DrawInstallDialog();
        if (!g.installOpen && !g.folderBrowserOpen) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

// ------------------------------------------------------------------ tabs

static void DrawLaunchControls() {
    if (ImGui::RadioButton("Direct", !g.useSteam)) { g.useSteam = false; SaveConfig(); }
    ImGui::SameLine(0, 20);
    if (ImGui::RadioButton("Steam", g.useSteam)) { g.useSteam = true; SaveConfig(); }
    if (g.useSteam) {
        ImGui::PushTextWrapPos(0);
        TextMuted("Launch options are managed in Steam.");
        ImGui::PopTextWrapPos();
    } else {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##options", "Launch options", g.launchOptions, sizeof(g.launchOptions));
        if (ImGui::IsItemDeactivatedAfterEdit()) SaveConfig();
    }
    if (ImGui::Checkbox("Minimize on launch", &g.minimizeOnLaunch)) SaveConfig();
}

static void DrawPlayTab() {
    const bool showCover = ImGui::GetContentRegionAvail().x > 670;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.078f, 0.090f, 0.110f, 1.0f));
    ImGui::BeginChild("##gamecard", ImVec2(0, 180), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar);

    const ImVec2 coverPos = ImGui::GetCursorScreenPos();
    const ImVec2 coverSize(190, 180);
    if (showCover) {
        ImGui::Dummy(coverSize);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(coverPos,
                           ImVec2(coverPos.x + coverSize.x, coverPos.y + coverSize.y), true);
        draw->AddRectFilled(coverPos,
                            ImVec2(coverPos.x + coverSize.x, coverPos.y + coverSize.y),
                            IM_COL32(16, 19, 24, 255));

        for (float x = coverPos.x + 8; x < coverPos.x + coverSize.x; x += 16)
            for (float y = coverPos.y + 8; y < coverPos.y + coverSize.y; y += 16)
                draw->AddCircleFilled(ImVec2(x, y), 0.8f, IM_COL32(255, 255, 255, 20));

        draw->AddCircleFilled(
            ImVec2(coverPos.x + coverSize.x - 20, coverPos.y + coverSize.y - 10), 70.0f,
            IM_COL32(47, 129, 247, 16));

        ImGui::PushFont(g_fontTitle);
        const char* glyph = "P";
        const ImVec2 glyphSize = ImGui::CalcTextSize(glyph);
        draw->AddText(ImVec2(coverPos.x + (coverSize.x - glyphSize.x) * 0.5f,
                            coverPos.y + (coverSize.y - glyphSize.y) * 0.5f - 8),
                      ui::AccentU, glyph);
        ImGui::PopFont();

        ImGui::PushFont(g_fontMono);
        draw->AddText(ImVec2(coverPos.x + 12, coverPos.y + coverSize.y - 22), ui::DimU,
                      "GARRY'S MOD");
        ImGui::PopFont();
        draw->PopClipRect();
        ImGui::SameLine(0, 0);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20, 14));
    ImGui::BeginChild("##gameinfo", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    {
        ImGui::PushFont(g_fontTitle);
        ImGui::TextUnformatted("Garry's Mod");
        ImGui::PopFont();
        ImGui::SameLine();
        Tag(g.gameRoot.empty() ? "Not installed" : "Installed",
            g.gameRoot.empty() ? ui::RedU : ui::GreenU);

        if (g.searching) {
            ImGui::TextColored(ui::Accent, "Searching for Garry's Mod...");
        } else if (g.gameRoot.empty()) {
            ImGui::TextColored(ui::Red, "Game folder is not set.");
        } else {
            ImGui::PushFont(g_fontMono);
            const auto path = U8(g.gameRoot);
            ImGui::TextUnformatted(path.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", path.c_str());
            ImGui::PopFont();
        }

        ImGui::TextColored(ui::Dim, "%s", g.useSteam ? "Steam - AppID 4000" : "Direct launch");

        ImGui::Dummy(ImVec2(0, 4));
        ImGui::BeginDisabled(g.installing);
        if (PrimaryButton("Play", ImVec2(88, 30))) {
            if (g.gameRoot.empty()) OpenInstallDialog(true);
            else LaunchGame();
        }
        ImGui::SameLine();
        if (ImGui::Button("Game folder", ImVec2(110, 30))) OpenPath(g.gameRoot);
        ImGui::SameLine();
        if (ImGui::Button("Refresh", ImVec2(80, 30))) {
            g.addonsDirty = true;
            if (g.gameRoot.empty()) StartSearch();
        }
        ImGui::SameLine();
        if (ImGui::Button("Set folder...", ImVec2(100, 30))) OpenInstallDialog(false);
        ImGui::EndDisabled();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();

    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();

    ImGui::Dummy(ImVec2(0, 10));

    const float available = ImGui::GetContentRegionAvail().x;
    const float gap = 10.0f;
    const float leftWidth = (available - gap) * 0.55f;

    BeginPanel("##quick", ImVec2(leftWidth, 184));
    PanelTitle("Quick launch");
    DrawLaunchControls();
    EndPanel();

    ImGui::SameLine(0, gap);

    BeginPanel("##content", ImVec2(0, 184));
    PanelTitle("Content");
    KV("Installed", std::to_string(g.addons.size() - g.downloaded));
    KV("Archive size", HumanSize(g.installedBytes));
    if (g.downloaded) {
        const auto label = "Ready to install (" + std::to_string(g.downloaded) + ")";
        if (PrimaryButton(label.c_str())) {
            g.showDownloads = true;
            g.tab = 2;
        }
    } else if (g.scanning) TextMuted("Checking addons...");
    EndPanel();
}

static void DrawSteamCMD(bool showSave) {
    ImGui::TextColored(ui::Muted, "SteamCMD");
    ImGui::BeginDisabled(g.installing || ClientBusy());
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##steamcmd", "Path to steamcmd.exe, steamcmd.sh or steamcmd",
                             g.steamcmdInput, sizeof(g.steamcmdInput));
    if (ImGui::Button("Find")) StartClientTask(false);
    ImGui::SameLine();
    if (ImGui::Button("Download SteamCMD")) StartClientTask(true);
    if (showSave) {
        ImGui::SameLine();
        if (PrimaryButton("Save path")) {
            auto path = fs::u8path(Trim(g.steamcmdInput));
            if (gmod::steamcmd::usable(path)) {
                g.steamcmd = path;
                g.addonsDirty = true;
                SaveConfig();
                g.clientStatus = "SteamCMD path saved.";
                g.clientError = false;
            } else {
                g.clientStatus = "Choose a valid SteamCMD executable.";
                g.clientError = true;
            }
        }
    }
    ImGui::EndDisabled();
    if (ClientBusy())
        ImGui::TextColored(ui::Accent, "%s", g.downloadingClient ? "Downloading SteamCMD..." : "Searching...");
    else if (!g.clientStatus.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(g.clientError ? ui::Red : ui::Green, "%s", g.clientStatus.c_str());
        ImGui::PopTextWrapPos();
    }
}

static void DrawAddonList() {
    const auto installed = "Installed (" + std::to_string(g.addons.size() - g.downloaded) + ")";
    const auto downloaded = "Ready to install (" + std::to_string(g.downloaded) + ")";
    if (ImGui::RadioButton(installed.c_str(), !g.showDownloads)) g.showDownloads = false;
    ImGui::SameLine();
    if (ImGui::RadioButton(downloaded.c_str(), g.showDownloads)) g.showDownloads = true;
    ImGui::SameLine();
    ImGui::BeginDisabled(g.scanning || g.installing);
    if (ImGui::Button(g.scanning ? "Scanning..." : "Refresh")) g.addonsDirty = true;
    ImGui::EndDisabled();

    const auto& root = g.gameRoot.empty() ? g.lastGameRoot : g.gameRoot;
    if (!root.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Open folder")) {
            auto dir = root / "garrysmod/addons";
            std::error_code ec;
            OpenPath(fs::is_directory(dir, ec) ? dir : root / "garrysmod");
        }
    }
    ImGui::Separator();
    if (g.showDownloads ? !g.downloaded : g.addons.size() == g.downloaded) {
        if (g.scanning) TextMuted("Checking addons...");
        else TextMuted(g.showDownloads ? "No cached downloads." : "No installed addons.");
        return;
    }
    const bool compact = ImGui::GetContentRegionAvail().x < 840;
    if (!ImGui::BeginTable("##addons", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                            ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY)) return;
    ImGui::TableSetupColumn("Addon", ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed, 115);
    ImGui::TableSetupColumn("Workshop ID", ImGuiTableColumnFlags_WidthFixed |
                            (compact ? ImGuiTableColumnFlags_Disabled : 0), 132);
    ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 88);
    ImGui::TableSetupColumn("File", ImGuiTableColumnFlags_WidthStretch |
                            (compact ? ImGuiTableColumnFlags_Disabled : 0));
    ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed, 178);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    for (const auto& addon : g.addons) {
        if (gmod::addons::needs_install(addon) != g.showDownloads) continue;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(addon.name.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s\n%s", addon.name.c_str(),
                                                       addon.id.c_str(), U8(addon.path).c_str());
        ImGui::TableNextColumn();
        ImGui::TextColored(ui::Muted, "%s", gmod::addons::label(addon.source));
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(addon.id.empty() ? "-" : addon.id.c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(addon.folder ? "Folder" : HumanSize(addon.size).c_str());
        ImGui::TableNextColumn();
        ImGui::TextColored(ui::Dim, "%s", U8(addon.path.filename()).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", U8(addon.path).c_str());
        ImGui::TableNextColumn();
        ImGui::PushID(U8(addon.path).c_str());
        ImGui::BeginDisabled(g.installing || ClientBusy() || g.searching);
        if (gmod::addons::needs_install(addon)) {
            ImGui::BeginDisabled(g.gameRoot.empty());
            if (ImGui::SmallButton("Install")) {
                g.installing = true;
                SetStatus("Installing from disk...");
                g.installTask.Start([root, client = g.steamcmd, entry = addon] {
                    return gmod::workshop::install_cached(root, client, entry);
                });
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
        } else if (!addon.id.empty() && !addon.folder) {
            if (ImGui::SmallButton("Update")) {
                if (addon.source == gmod::addons::Source::workshop) {
                    pendingAction = addon;
                    confirmUpdate = true;
                } else StartInstall(&addon);
            }
            ImGui::SameLine();
        }
        if (ImGui::SmallButton(g.showDownloads ? "Discard" : "Remove")) {
            pendingAction = addon;
            confirmUpdate = false;
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    ImGui::EndTable();
}

static void DrawAddonConfirmation() {
    if (!pendingAction) return;
    const auto& root = g.gameRoot.empty() ? g.lastGameRoot : g.gameRoot;
    const char* title = confirmUpdate ? "Update Steam addon?" :
        (gmod::addons::needs_install(*pendingAction) ? "Discard download?" : "Remove addon?");
    if (!ImGui::IsPopupOpen(title)) ImGui::OpenPopup(title);
    ImGui::SetNextWindowSize(ImVec2(480, 0), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20, 18));
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("%s", pendingAction->name.c_str());
        if (pendingAction->source == gmod::addons::Source::vrmod) {
            for (const auto& file : gmod::addons::vrmod_files(root))
                ImGui::TextWrapped("%s", U8(file.lexically_relative(root)).c_str());
        } else ImGui::TextWrapped("%s", U8(pendingAction->path).c_str());
        if (!confirmUpdate) ImGui::TextWrapped("Move this item to .pgl-removed? You can restore it manually.");
        if (pendingAction->source == gmod::addons::Source::workshop) {
            ImGui::TextWrapped("This changes the downloaded file only. Steam may restore it while subscribed.");
            if (ImGui::Button("Manage subscription"))
                OpenUrl(("https://steamcommunity.com/sharedfiles/filedetails/?id=" + pendingAction->id).c_str());
        }
        ImGui::Separator();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            pendingAction.reset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        const char* action = confirmUpdate ? "Update" :
            (pendingAction && gmod::addons::needs_install(*pendingAction) ? "Discard" : "Remove");
        if (ImGui::Button(action) && pendingAction) {
            if (confirmUpdate) StartInstall(&*pendingAction);
            else {
                g.installing = true;
                SetStatus("Removing addon...");
                g.installTask.Start([root, client = g.steamcmd, entry = *pendingAction] {
                    return gmod::workshop::remove_addon(root, client, entry);
                });
            }
            pendingAction.reset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

static void DrawManualInstall() {
    BeginPanel("##workshop_install", ImVec2(0, 344));
    PanelTitle("Install from Workshop");
    ImGui::TextColored(ui::Muted, "Install into garrysmod/addons/gma, then restart the game.");

    ImGui::TextColored(ui::Muted, "Workshop ID or link");
    ImGui::SetNextItemWidth(-1);
    const bool submit = ImGui::InputTextWithHint("##workshop_item", "123456789 or sharedfiles link",
                            g.workshopItem, sizeof(g.workshopItem), ImGuiInputTextFlags_EnterReturnsTrue);

    DrawSteamCMD(false);
    ImGui::Dummy(ImVec2(0, 2));
    ImGui::BeginDisabled(g.installing || ClientBusy());
    if (PrimaryButton("Install", ImVec2(100, 0)) || submit) StartInstall();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Open Workshop", ImVec2(130, 0)))
        OpenUrl("https://steamcommunity.com/app/4000/workshop/");
    ImGui::SameLine();
    if (g.installing) ImGui::TextColored(ui::Accent, "Installing...");
    EndPanel();

    ImGui::Dummy(ImVec2(0, 10));

    BeginPanel("##workshop_installed", ImVec2(0, std::max(150.0f, ImGui::GetContentRegionAvail().y)));
    DrawAddonList();
    EndPanel();
}

static void DrawWorkshopTab() {
    if (!ImGui::BeginTabBar("##workshop_tabs")) return;
    if (ImGui::BeginTabItem("Browse Workshop")) {
        if (browser.failed) {
            ImGui::TextWrapped("The embedded browser could not start. Check Qt 6 WebEngine or use Install by link.");
            if (ImGui::Button("Retry")) browser.failed = false;
            ImGui::SameLine();
            if (ImGui::Button("Open Workshop in browser")) OpenUrl("https://steamcommunity.com/app/4000/workshop/");
        } else if (g_window && !showManual && !g.installOpen && !g.folderBrowserOpen) {
#ifdef _WIN32
            auto parent = reinterpret_cast<std::uintptr_t>(glfwGetWin32Window(g_window));
#else
            auto parent = glfwGetX11Window(g_window);
#endif
            const auto pos = ImGui::GetCursorScreenPos();
            auto space = ImGui::GetContentRegionAvail();
            if (space.y > 90 && space.x > 100 && browser.start(parent)) {
                browser.visible = true;
                browser.position(int(pos.x), int(pos.y), int(space.x), int(space.y));
                ImGui::TextColored(ui::Muted, "Loading Steam Workshop...");
            }
        }
        ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Install by link", nullptr, showManual ? ImGuiTabItemFlags_SetSelected : 0)) {
        showManual = false;
        DrawManualInstall();
        ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
}

static void DrawAddonsTab() {
    BeginPanel("##addons", ImVec2(0, std::max(180.0f, ImGui::GetContentRegionAvail().y)));
    DrawAddonList();
    EndPanel();
}

static void DrawSettingsTab() {
    const float available = ImGui::GetContentRegionAvail().x;
    const float gap = 10.0f;
    const float leftWidth = (available - gap) * 0.58f;

    BeginPanel("##settings_install", ImVec2(leftWidth, 348));
    PanelTitle("Installation");

    ImGui::TextColored(ui::Muted, "Garry's Mod folder");
    ImGui::BeginDisabled(g.installing);
    static char gamePath[1024];
    CopyToBuffer(gamePath, sizeof(gamePath), g.gameRoot.empty() ? "" : U8(g.gameRoot));
    ImGui::SetNextItemWidth(-110);
    ImGui::InputText("##game_path", gamePath, sizeof(gamePath), ImGuiInputTextFlags_ReadOnly);
    ImGui::SameLine();
    if (ImGui::Button("Change...", ImVec2(100, 0))) OpenInstallDialog(false);

    if (ImGui::Button("Search again", ImVec2(110, 0))) StartSearch();
    ImGui::SameLine();
    if (ImGui::Button("Open game folder", ImVec2(140, 0))) OpenPath(g.gameRoot);
    ImGui::EndDisabled();

    ImGui::Separator();
    DrawSteamCMD(true);
    EndPanel();

    ImGui::SameLine(0, gap);

    BeginPanel("##settings_launch", ImVec2(0, 348));
    PanelTitle("Launch");
    DrawLaunchControls();
    ImGui::Separator();
    ImGui::TextColored(ui::Dim, "Platform");
    ImGui::TextUnformatted(
#ifdef _WIN32
        "Windows"
#else
        "Linux"
#endif
    );
    EndPanel();
}

static void DrawAboutTab() {
    BeginPanel("##about", ImVec2(0, 414));
    const auto pos = ImGui::GetCursorScreenPos();
    constexpr float side = 96;
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(pos, ImVec2(pos.x + side, pos.y + side), IM_COL32(0, 137, 224, 255), 12);
    ImGui::PushFont(g_logoFont);
    const auto size = ImGui::CalcTextSize("pgl");
    draw->AddText(ImVec2(pos.x + (side - size.x) / 2, pos.y + (side - size.y) / 2 - 2),
                  IM_COL32_WHITE, "pgl");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(side, side));
    ImGui::SameLine(0, 20);
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(0, 10));
    ImGui::PushFont(g_fontTitle);
    ImGui::TextUnformatted("PGL Launcher");
    ImGui::PopFont();
    ImGui::TextColored(ui::Muted, "Version 0.1.0  /  Garry's Mod launcher and addon manager");
    ImGui::EndGroup();
    ImGui::Separator();

    ImGui::TextColored(ui::Dim, "DEVELOPERS");
    ImGui::TextUnformatted("@insarchik");
    ImGui::SameLine(0, 16);
    ImGui::TextUnformatted("@ZUSERTOK");

    ImGui::Dummy(ImVec2(0, 6));
    ImGui::TextColored(ui::Dim, "PLATFORMS");
    ImGui::TextUnformatted("Windows - Linux");

    ImGui::Dummy(ImVec2(0, 6));
    ImGui::TextColored(ui::Dim, "STACK");
    ImGui::TextUnformatted("C++17 - CMake - Dear ImGui");

    ImGui::Dummy(ImVec2(0, 6));
    if (ImGui::Button("Open GitHub repository", ImVec2(170, 0)))
        OpenUrl("https://github.com/sarsembekowa245-star/pgl");

    ImGui::Dummy(ImVec2(0, 8));
    ImGui::TextColored(ui::Dim, "Unofficial launcher. Individual game builds may require Steam.");
    EndPanel();
}

// ------------------------------------------------------------------ layout

static void DrawSidebar() {
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::PushFont(g_fontSmall);
    ImGui::TextColored(ui::Dim, "LIBRARY");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 2));

    NavItem("Play", 0, 0);
    NavItem("Workshop", 1, 1);
    NavItem("Addons", 2, 2);
    NavItem("Settings", 3, 3);
    NavItem("About", 4, 4);

    const float remaining = ImGui::GetContentRegionAvail().y;
    if (remaining > 78.0f) ImGui::Dummy(ImVec2(0, remaining - 78.0f));

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.067f, 0.078f, 0.102f, 1.0f));
    ImGui::BeginChild("##game_chip", ImVec2(0, 68), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar);
    {
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled(
            ImVec2(pos.x + 5, pos.y + 7), 3.5f,
            g.gameRoot.empty() ? ui::RedU : ui::GreenU);
        ImGui::Dummy(ImVec2(14, 0));
        ImGui::SameLine(0, 4);
        ImGui::BeginGroup();
        ImGui::TextUnformatted("Garry's Mod");
        ImGui::TextColored(ui::Dim, "%s",
                           g.searching ? "Searching..."
                                       : (g.gameRoot.empty() ? "Not found" : "Folder found"));
        ImGui::EndGroup();
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

static void DrawMainContent() {
    static const char* titles[] = {"Garry's Mod", "Workshop", "Addons", "Settings", "About"};
    static const char* subtitles[] = {
        "Install, launch and quick access",
        "Workshop downloads and installed content",
        "Local files, Workshop and downloaded cache",
        "Paths, launch and behavior",
        "Developers and build information",
    };

    ImGui::PushFont(g_fontTitle);
    ImGui::TextUnformatted(titles[g.tab]);
    ImGui::PopFont();
    ImGui::TextColored(ui::Muted, "%s", subtitles[g.tab]);

    ImGui::Dummy(ImVec2(0, 6));

    if (!g.status.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(g.statusError ? ui::Red : ui::Green, "%s", g.status.c_str());
        ImGui::PopTextWrapPos();
    }

    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 4));

    static int previousTab = -1;
    if (previousTab != g.tab && (g.tab == 1 || g.tab == 2) && !g.scanning) g.addonsDirty = true;
    if (g.addonsDirty) RefreshAddons(true);
    previousTab = g.tab;

    switch (g.tab) {
        case 0: DrawPlayTab(); break;
        case 1: DrawWorkshopTab(); break;
        case 2: DrawAddonsTab(); break;
        case 3: DrawSettingsTab(); break;
        default: DrawAboutTab(); break;
    }
}

static void DrawApp() {
    ImGuiIO& io = ImGui::GetIO();

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoScrollWithMouse);

    // top bar
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.039f, 0.047f, 0.059f, 1.0f));
    ImGui::BeginChild("##topbar", ImVec2(0, 44), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar);
    {
        ImGui::SetCursorPos(ImVec2(14, 10));
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(24, 24));
        ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + 24, pos.y + 24),
                                                 ui::AccentU);
        ImGui::PushFont(g_fontBold);
        const ImVec2 letterSize = ImGui::CalcTextSize("P");
        ImGui::GetWindowDrawList()->AddText(
            ImVec2(pos.x + (24 - letterSize.x) * 0.5f, pos.y + (24 - letterSize.y) * 0.5f),
            IM_COL32(255, 255, 255, 255), "P");
        ImGui::PopFont();

        ImGui::SameLine(0, 10);
        ImGui::SetCursorPosY(13);
        ImGui::TextUnformatted("PGL Launcher");
        ImGui::SameLine();
        ImGui::TextColored(ui::Dim, "0.1.0");

        const char* state = g.gameRoot.empty() ? "Garry's Mod not found" : "Garry's Mod detected";
        const float width = ImGui::CalcTextSize(state).x;
        ImGui::SameLine(ImGui::GetWindowWidth() - width - 16);
        ImGui::TextColored(g.gameRoot.empty() ? ui::Red : ui::Green, "%s", state);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 10));
    ImGui::BeginChild("##body", ImVec2(0, 0), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar);

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.055f, 0.063f, 0.075f, 1.0f));
    ImGui::BeginChild("##sidebar", ImVec2(io.DisplaySize.x < 1000 ? 168 : 216, 0), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar);
    DrawSidebar();
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::SameLine(0, 0);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24, 16));
    ImGui::BeginChild("##main", ImVec2(0, 0), ImGuiChildFlags_None);
    DrawMainContent();
    ImGui::EndChild();
    ImGui::PopStyleVar();

    ImGui::EndChild();
    ImGui::PopStyleVar();

    DrawAddonConfirmation();
    DrawFolderDialog();
    ImGui::End();
    ImGui::PopStyleVar();
}

// ------------------------------------------------------------------ entry point

struct ConsoleLog {
    ConsoleLog() {
        std::fputs(gmod::workshop::serost, stderr);
        std::fputs("\nPGL Launcher | Start\n", stderr);
        std::fflush(stderr);
    }
    ~ConsoleLog() {
        std::fputs("PGL Launcher | Exit\n\n", stderr);
        std::fputs(gmod::workshop::serost, stderr);
        std::fflush(stderr);
    }
};

static int RunApp() {
    ConsoleLog consoleLog;
    if (!glfwInit()) {
#ifdef _WIN32
        MessageBoxW(nullptr, L"Failed to initialize GLFW.", L"PGL Launcher", MB_ICONERROR);
#endif
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    int width = 1280, height = 800;
    if (auto* monitor = glfwGetPrimaryMonitor()) {
        int workWidth, workHeight;
        glfwGetMonitorWorkarea(monitor, nullptr, nullptr, &workWidth, &workHeight);
        width = std::clamp(workWidth - 32, 800, width);
        height = std::clamp(workHeight - 64, 540, height);
    }
    g_window = glfwCreateWindow(width, height, "PGL Launcher", nullptr, nullptr);
    if (!g_window) {
        glfwTerminate();
#ifdef _WIN32
        MessageBoxW(nullptr, L"Failed to create the window.", L"PGL Launcher", MB_ICONERROR);
#endif
        return 1;
    }

    glfwSetWindowSizeLimits(g_window, 800, 540, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwMakeContextCurrent(g_window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

    LoadFonts();
    SetupStyle();

    ImGui_ImplGlfw_InitForOpenGL(g_window, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    LoadConfig();
    StartClientTask(false, true);
    if (g.gameRoot.empty()) StartSearch();

    bool wasFocused = true;
    while (!glfwWindowShouldClose(g_window)) {
        glfwPollEvents();
        const bool focused = glfwGetWindowAttrib(g_window, GLFW_FOCUSED) != 0;
        if (focused && !wasFocused) g.addonsDirty = true;
        wasFocused = focused;
        PollBackgroundWork();
        if (glfwGetWindowAttrib(g_window, GLFW_ICONIFIED)) {
            glfwWaitEventsTimeout(0.1);
            continue;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        browser.visible = false;
        DrawApp();
        if (!browser.visible) browser.position(0, 0, 0, 0);
        ImGui::Render();

        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(g_window, &width, &height);
        glViewport(0, 0, width, height);
        glClearColor(0.047f, 0.055f, 0.067f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(g_window);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(g_window);
    glfwTerminate();
    return 0;
}

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    return RunApp();
}
#else
int main(int argc, char** argv) {
    if (argc > 2 && std::strcmp(argv[1], "--install-cached") == 0) {
        LoadConfig();
        if (g.gameRoot.empty()) {
            std::fputs("Select the game folder in PGL first.\n", stderr);
            return 1;
        }
        int errors = 0;
        for (int i = 2; i < argc; ++i) {
            RefreshAddons();
            const auto id = gmod::workshop::item_id(argv[i]);
            const auto it = std::find_if(g.addons.begin(), g.addons.end(),
                [&](const auto& entry) { return !id.empty() && entry.id == id; });
            if (it == g.addons.end()) {
                std::fprintf(stderr, "Not found: %s\n", argv[i]);
                ++errors;
            } else if (!gmod::addons::needs_install(*it)) {
                std::printf("Already present: %s\n", U8(it->path).c_str());
            } else {
                auto result = gmod::workshop::install_cached(g.gameRoot, g.steamcmd, *it);
                if (result.status == gmod::workshop::Status::installed)
                    std::printf("Installed %s: %s\n", it->name.c_str(), U8(result.file).c_str());
                else {
                    std::fprintf(stderr, "Cannot install %s. Check archive, free space and permissions.\n", id.c_str());
                    ++errors;
                }
            }
        }
        return errors ? 1 : 0;
    }
    if (argc == 2 && std::strcmp(argv[1], "--remove-vrmod") == 0) {
        LoadConfig();
        if (g.gameRoot.empty()) {
            std::fputs("Select the game folder in PGL first.\n", stderr);
            return 1;
        }
        RefreshAddons();
        for (const auto& entry : g.addons) {
            if (entry.source != gmod::addons::Source::vrmod) continue;
            auto result = gmod::workshop::remove_addon(g.gameRoot, g.steamcmd, entry);
            if (result.status != gmod::workshop::Status::removed ||
                !gmod::addons::vrmod_files(g.gameRoot).empty()) {
                std::fprintf(stderr, "Could not remove all VRMod files. Check permissions. %s\n",
                             U8(result.file).c_str());
                return 1;
            }
            std::printf("VRMod modules removed. Backup: %s\n", U8(result.file).c_str());
            return 0;
        }
        std::puts("No VRMod modules or settings found.");
        return 0;
    }
    // Проверка из AppImage без дисплея и без изменения настроек.
    const bool listAddons = argc == 2 && std::strcmp(argv[1], "--list-addons") == 0;
    if (listAddons || (argc == 2 && std::strcmp(argv[1], "--check-game") == 0)) {
        LoadConfig();
        if (g.gameRoot.empty()) StartSearch();
        while (g.searching) {
            PollBackgroundWork(false);
            if (g.searching) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (listAddons) {
            RefreshAddons();
            for (const auto& item : g.addons)
                std::printf("%s | %s | %s | %s\n", item.name.c_str(), item.id.c_str(),
                            gmod::addons::label(item.source), U8(item.path).c_str());
            return 0;
        }
        std::puts(g.gameRoot.empty() ? "Game not found" : U8(g.gameRoot).c_str());
        return g.gameRoot.empty() ? 1 : 0;
    }
    return RunApp();
}
#endif
