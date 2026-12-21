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
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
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
        thread_ = std::thread([state, fn = std::move(fn)]() mutable {
            T value = fn();
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                state->result = std::move(value);
            }
            state->done.store(true);
        });
    }

    bool Poll(T& out) {
        if (!state_ || !state_->done.load()) return false;
        if (thread_.joinable()) thread_.join();
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->result) return false;
        out = std::move(*state_->result);
        state_->result.reset();
        return true;
    }

private:
    struct State {
        std::mutex mutex;
        std::optional<T> result;
        std::atomic<bool> done{false};
    };

    std::shared_ptr<State> state_;
    std::thread thread_;
};

// ------------------------------------------------------------------ app state

struct AddonEntry {
    fs::path path;
    std::uintmax_t size = 0;
};

struct AppState {
    fs::path gameRoot;
    fs::path steamcmd;

    int tab = 0;
    std::string status;
    bool statusError = false;

    bool searching = false;
    BackgroundTask<std::optional<fs::path>> searchTask;

    bool installOpen = false;
    bool focusInstall = false;
    bool focusFolderInput = false;
    std::string installError;
    char folderInput[1024] = {};

    bool folderBrowserOpen = false;
    bool focusBrowser = false;
    fs::path browserPath;

    bool installing = false;
    BackgroundTask<gmod::workshop::Result> installTask;
    char workshopItem[512] = {};
    char steamcmdInput[1024] = {};

    char launchOptions[256] = "-dxlevel 95 -console";
    bool useSteam = false;
#ifndef _WIN32
    pid_t gamePid = -1;
#endif
    bool minimizeOnLaunch = true;

    std::vector<AddonEntry> addons;
    bool addonsDirty = true;
};

static AppState g;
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
    out << "game=" << U8(g.gameRoot) << "\n";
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
            g.gameRoot.clear();
        }
    }
}

static void OpenPath(const fs::path& path) {
    if (path.empty()) return;
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", path.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    const std::string command = "xdg-open '" + path.string() + "' >/dev/null 2>&1 &";
    std::system(command.c_str());
#endif
}

static void OpenUrl(const char* url) {
#ifdef _WIN32
    const std::wstring wide(url, url + std::strlen(url));
    ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    const std::string command = std::string("xdg-open '") + url + "' >/dev/null 2>&1 &";
    std::system(command.c_str());
#endif
}

static void LaunchGame() {
    if (g.gameRoot.empty()) {
        SetStatus("Select the Garry's Mod folder first.", true);
        return;
    }
    SaveConfig();
    if (g.useSteam) {
        OpenUrl("steam://rungameid/4000");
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

static void RefreshAddons() {
    g.addons.clear();
    g.addonsDirty = false;
    if (g.gameRoot.empty()) return;

    const fs::path dir = g.gameRoot / "garrysmod" / "addons";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;

    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_regular_file(entryEc) || it->path().extension() != ".gma") continue;
        g.addons.push_back({it->path(), it->file_size(entryEc)});
    }

    std::sort(g.addons.begin(), g.addons.end(), [](const AddonEntry& a, const AddonEntry& b) {
        return a.path.filename().wstring() < b.path.filename().wstring();
    });
}

static void StartSearch() {
    if (g.searching) return;
    g.searching = true;
    g.searchTask.Start([] { return gmod::find_installation(); });
}

static void OpenInstallDialog(bool missing) {
    g.installOpen = true;
    g.focusInstall = true;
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

static void StartInstall() {
    if (g.installing) return;
    if (g.gameRoot.empty()) {
        SetStatus("Select the Garry's Mod folder first.", true);
        return;
    }

    const std::string steamcmd = Trim(g.steamcmdInput);
    if (steamcmd.empty()) {
        SetStatus("Enter the SteamCMD path.", true);
        return;
    }

    const std::string item = Trim(g.workshopItem);
    if (item.empty()) {
        SetStatus("Enter a Workshop ID or link.", true);
        return;
    }

    g.steamcmd = FromU8(steamcmd.c_str());
    SaveConfig();
    g.installing = true;
    SetStatus("Installing Workshop item...");

    const fs::path game = g.gameRoot;
    const fs::path client = g.steamcmd;
    g.installTask.Start([game, client, item] {
        return gmod::workshop::install(game, client, item);
    });
}

static void PollBackgroundWork(bool saveSearch = true) {
#ifndef _WIN32
    if (g.gamePid > 0) {
        int status = 0;
        const auto done = waitpid(g.gamePid, &status, WNOHANG);
        if (done == g.gamePid || (done < 0 && errno == ECHILD)) {
            g.gamePid = -1;
            const bool failed = !WIFEXITED(status) || WEXITSTATUS(status) != 0;
            if (g.minimizeOnLaunch && g_window) glfwRestoreWindow(g_window);
            SetStatus(failed ? "Game process failed. Check the game files or try Steam." : "Game process exited.", failed);
        }
    }
#endif
    if (g.searching) {
        std::optional<fs::path> result;
        if (g.searchTask.Poll(result)) {
            g.searching = false;
            if (result && !result->empty()) {
                g.gameRoot = *result;
                g.addonsDirty = true;
                SetStatus("Garry's Mod found: " + U8(g.gameRoot));
                if (saveSearch) SaveConfig();
            } else if (g.gameRoot.empty()) {
                SetStatus("Game not found. Select your game folder.", true);
                OpenInstallDialog(true);
            }
        }
    }

    if (g.installing) {
        gmod::workshop::Result result{};
        if (g.installTask.Poll(result)) {
            g.installing = false;
            switch (result.status) {
                case gmod::workshop::Status::installed:
                    SetStatus("Installed: " + U8(result.file.filename()));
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
                    SetStatus("SteamCMD was not found. Check the path and permissions.", true);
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
    ImGuiIO& io = ImGui::GetIO();

    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(640, 480), ImGuiCond_Always);
    if (g.focusBrowser) {
        ImGui::SetNextWindowFocus();
        g.focusBrowser = false;
    }
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.078f, 0.090f, 0.110f, 1.0f));
    ImGui::Begin("##folder_browser", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);

    ImGui::PushFont(g_fontTitle);
    ImGui::TextUnformatted("Choose a folder");
    ImGui::PopFont();

    ImGui::TextColored(ui::Muted, "%s", U8(g.browserPath).c_str());

    if (ImGui::Button("Up")) {
        const fs::path parent = g.browserPath.parent_path();
        if (!parent.empty() && parent != g.browserPath) g.browserPath = parent;
    }
    ImGui::SameLine();
    if (ImGui::Button("Use current folder")) {
        CopyToBuffer(g.folderInput, sizeof(g.folderInput), U8(g.browserPath));
        g.folderBrowserOpen = false;
        g.installOpen = true;
        g.focusInstall = true;
        g.focusFolderInput = true;
    }

    ImGui::Separator();
    ImGui::TextDisabled("Double-click a folder to open it.");

    ImGui::BeginChild("##dirs", ImVec2(0, -36), ImGuiChildFlags_Borders);
    std::error_code ec;
    std::vector<fs::path> dirs;
    fs::directory_iterator it(g.browserPath, fs::directory_options::skip_permission_denied, ec);
    for (fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
        std::error_code entryEc;
        if (it->is_directory(entryEc)) dirs.push_back(it->path());
    }
    std::sort(dirs.begin(), dirs.end());

    if (dirs.empty()) {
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

    if (ImGui::Button("Cancel", ImVec2(90, 0))) {
        g.folderBrowserOpen = false;
        g.installOpen = true;
        g.focusInstall = true;
        g.focusFolderInput = true;
    }

    ImGui::End();
    ImGui::PopStyleColor();
}

static void DrawInstallDialog() {
    ImGuiIO& io = ImGui::GetIO();

    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(560, 0), ImGuiCond_Always);
    if (g.focusInstall) {
        ImGui::SetNextWindowFocus();
        g.focusInstall = false;
    }
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.078f, 0.090f, 0.110f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20, 18));
    ImGui::Begin("##install_dialog", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings);

    ImGui::PushFont(g_fontTitle);
    ImGui::TextUnformatted("Select Garry's Mod folder");
    ImGui::PopFont();
    ImGui::SameLine(ImGui::GetWindowWidth() - 40.0f);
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
    ImGui::InputTextWithHint("##folder", "E:\\SteamLibrary\\steamapps\\common\\GarrysMod",
                            g.folderInput, sizeof(g.folderInput));
    ImGui::SameLine();
    if (ImGui::Button("Browse...", ImVec2(100, 0))) OpenFolderBrowser();

    ImGui::TextColored(ui::Dim, "Looking for garrysmod/gameinfo.txt or gameinfo.txt inside garrysmod.");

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

    const float buttonsWidth = 190.0f;
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - buttonsWidth);
    if (ImGui::Button("Cancel", ImVec2(90, 0))) {
        g.installOpen = false;
        g.installError.clear();
    }
    ImGui::SameLine();
    if (PrimaryButton("Continue", ImVec2(90, 0))) SubmitFolder();

    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

// ------------------------------------------------------------------ tabs

static void DrawLaunchControls() {
    if (ImGui::RadioButton("Direct", !g.useSteam)) { g.useSteam = false; SaveConfig(); }
    ImGui::SameLine(0, 20);
    if (ImGui::RadioButton("Steam", g.useSteam)) { g.useSteam = true; SaveConfig(); }
    if (g.useSteam) {
        ImGui::TextColored(ui::Muted, "Launch options are managed in Steam.");
    } else {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##options", "Launch options", g.launchOptions, sizeof(g.launchOptions));
        if (ImGui::IsItemDeactivatedAfterEdit()) SaveConfig();
    }
    if (ImGui::Checkbox("Minimize on launch", &g.minimizeOnLaunch)) SaveConfig();
}

static void DrawPlayTab() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.078f, 0.090f, 0.110f, 1.0f));
    ImGui::BeginChild("##gamecard", ImVec2(0, 180), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar);

    const ImVec2 coverPos = ImGui::GetCursorScreenPos();
    const ImVec2 coverSize(190, 180);
    ImGui::Dummy(coverSize);

    {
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
    }

    ImGui::SameLine(0, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20, 14));
    ImGui::BeginChild("##gameinfo", ImVec2(0, 180), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar);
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
            ImGui::TextWrapped("%s", U8(g.gameRoot).c_str());
            ImGui::PopFont();
        }

        ImGui::TextColored(ui::Dim, "%s", g.useSteam ? "Steam - AppID 4000" : "Direct launch");

        ImGui::Dummy(ImVec2(0, 4));
        if (PrimaryButton("Play", ImVec2(88, 30))) LaunchGame();
        ImGui::SameLine();
        if (ImGui::Button("Game folder", ImVec2(110, 30))) OpenPath(g.gameRoot);
        ImGui::SameLine();
        if (ImGui::Button("Refresh", ImVec2(80, 30))) StartSearch();
        ImGui::SameLine();
        if (ImGui::Button("Set folder...", ImVec2(100, 30))) OpenInstallDialog(false);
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
    KV("Workshop addons", std::to_string(g.addons.size()));
    KV("Game folder", g.gameRoot.empty() ? "not set" : "selected");
    KV("Disk usage", [&] {
        std::uintmax_t total = 0;
        for (const AddonEntry& addon : g.addons) total += addon.size;
        return HumanSize(total);
    }());
    ImGui::Dummy(ImVec2(0, 2));
    ImGui::ProgressBar(0.38f, ImVec2(-1, 4), "");
    ImGui::TextColored(ui::Dim, "Local addons folder");
    EndPanel();
}

static void DrawWorkshopTab() {
    BeginPanel("##workshop_install", ImVec2(0, 264));
    PanelTitle("Install from Workshop");
    ImGui::TextColored(ui::Muted, "SteamCMD downloads the item into garrysmod/addons.");

    ImGui::TextColored(ui::Muted, "Workshop ID or link");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##workshop_item", "123456789 or sharedfiles link",
                            g.workshopItem, sizeof(g.workshopItem));

    ImGui::TextColored(ui::Muted, "SteamCMD path");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##steamcmd", "C:\\SteamCMD\\steamcmd.exe or /home/user/steamcmd/steamcmd.sh",
                            g.steamcmdInput, sizeof(g.steamcmdInput));

    ImGui::Dummy(ImVec2(0, 2));
    ImGui::BeginDisabled(g.installing);
    if (PrimaryButton("Install", ImVec2(100, 0))) StartInstall();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Open Workshop", ImVec2(130, 0)))
        OpenUrl("https://steamcommunity.com/app/4000/workshop/");
    ImGui::SameLine();
    if (g.installing) ImGui::TextColored(ui::Accent, "Installing...");
    EndPanel();

    ImGui::Dummy(ImVec2(0, 10));

    BeginPanel("##workshop_installed", ImVec2(0, 300));
    PanelTitle("Installed addons");
    if (ImGui::Button("Refresh", ImVec2(90, 0))) g.addonsDirty = true;
    ImGui::SameLine();
    if (ImGui::Button("Open addons folder", ImVec2(150, 0)))
        OpenPath(g.gameRoot / "garrysmod" / "addons");

    ImGui::Separator();

    if (g.addons.empty()) {
        ImGui::TextColored(ui::Dim, "No .gma addons found.");
    } else if (ImGui::BeginTable("##addon_table", 3,
                                ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                    ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 90);
        ImGui::TableSetupColumn("Path", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();

        for (const AddonEntry& addon : g.addons) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(addon.path.filename().u8string().c_str());
            ImGui::TableNextColumn();
            ImGui::TextColored(ui::Muted, "%s", HumanSize(addon.size).c_str());
            ImGui::TableNextColumn();
            ImGui::PushFont(g_fontMono);
            ImGui::TextColored(ui::Dim, "%s", U8(addon.path).c_str());
            ImGui::PopFont();
        }
        ImGui::EndTable();
    }
    EndPanel();
}

static void DrawAddonsTab() {
    BeginPanel("##addons", ImVec2(0, 420));
    PanelTitle("Local addons");
    ImGui::SameLine();
    ImGui::TextColored(ui::Dim, "%zu items", g.addons.size());

    if (ImGui::Button("Refresh", ImVec2(90, 0))) g.addonsDirty = true;
    ImGui::SameLine();
    if (ImGui::Button("Open addons folder", ImVec2(150, 0)))
        OpenPath(g.gameRoot / "garrysmod" / "addons");

    ImGui::Separator();

    if (g.addons.empty()) {
        ImGui::TextColored(ui::Dim, "No .gma addons found.");
    } else if (ImGui::BeginTable("##addons_table", 3,
                                ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                                    ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("Addon", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 90);
        ImGui::TableSetupColumn("File", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();

        for (const AddonEntry& addon : g.addons) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(addon.path.filename().u8string().c_str());
            ImGui::TableNextColumn();
            ImGui::TextColored(ui::Muted, "%s", HumanSize(addon.size).c_str());
            ImGui::TableNextColumn();
            ImGui::PushFont(g_fontMono);
            ImGui::TextColored(ui::Dim, "%s", U8(addon.path).c_str());
            ImGui::PopFont();
        }
        ImGui::EndTable();
    }
    EndPanel();
}

static void DrawSettingsTab() {
    const float available = ImGui::GetContentRegionAvail().x;
    const float gap = 10.0f;
    const float leftWidth = (available - gap) * 0.58f;

    BeginPanel("##settings_install", ImVec2(leftWidth, 274));
    PanelTitle("Installation");

    ImGui::TextColored(ui::Muted, "Garry's Mod folder");
    static char gamePath[1024];
    CopyToBuffer(gamePath, sizeof(gamePath), g.gameRoot.empty() ? "" : U8(g.gameRoot));
    ImGui::SetNextItemWidth(-110);
    ImGui::InputText("##game_path", gamePath, sizeof(gamePath), ImGuiInputTextFlags_ReadOnly);
    ImGui::SameLine();
    if (ImGui::Button("Change...", ImVec2(100, 0))) OpenInstallDialog(false);

    if (ImGui::Button("Search again", ImVec2(110, 0))) StartSearch();
    ImGui::SameLine();
    if (ImGui::Button("Open game folder", ImVec2(140, 0))) OpenPath(g.gameRoot);

    ImGui::Separator();
    ImGui::TextColored(ui::Muted, "SteamCMD");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##settings_steamcmd", "Path to steamcmd.exe / steamcmd.sh",
                            g.steamcmdInput, sizeof(g.steamcmdInput));
    if (PrimaryButton("Save settings", ImVec2(120, 0))) {
        g.steamcmd = FromU8(Trim(g.steamcmdInput).c_str());
        SaveConfig();
        SetStatus("Settings saved.");
    }
    EndPanel();

    ImGui::SameLine(0, gap);

    BeginPanel("##settings_launch", ImVec2(0, 274));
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
                                       : (g.gameRoot.empty() ? "Not found" : "Game folder found"));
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
        "Local files and folders",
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

    if (g.tab == 2 && g.addonsDirty) RefreshAddons();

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
    ImGui::BeginChild("##sidebar", ImVec2(216, 0), ImGuiChildFlags_None,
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

    if (g.installOpen || g.folderBrowserOpen) {
        // Block and dim the launcher underneath while a dialog is open.
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.02f, 0.024f, 0.031f, 0.72f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::Begin("##dim", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                         ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoBringToFrontOnFocus |
                         ImGuiWindowFlags_NoScrollbar);
        ImGui::SetCursorPos(ImVec2(0, 0));
        ImGui::InvisibleButton("##modal_block", io.DisplaySize);
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    ImGui::End();
    ImGui::PopStyleVar();

    if (g.installOpen) DrawInstallDialog();
    if (g.folderBrowserOpen) DrawFolderBrowser();
}

// ------------------------------------------------------------------ entry point

static int RunApp() {
    if (!glfwInit()) {
#ifdef _WIN32
        MessageBoxW(nullptr, L"Failed to initialize GLFW.", L"PGL Launcher", MB_ICONERROR);
#endif
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    g_window = glfwCreateWindow(1280, 800, "PGL Launcher", nullptr, nullptr);
    if (!g_window) {
        glfwTerminate();
#ifdef _WIN32
        MessageBoxW(nullptr, L"Failed to create the window.", L"PGL Launcher", MB_ICONERROR);
#endif
        return 1;
    }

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
    RefreshAddons();
    if (g.gameRoot.empty()) StartSearch();

    while (!glfwWindowShouldClose(g_window)) {
        glfwPollEvents();
        PollBackgroundWork();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        DrawApp();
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
    // Проверка из AppImage без дисплея и без изменения настроек.
    if (argc == 2 && std::strcmp(argv[1], "--check-game") == 0) {
        LoadConfig();
        if (g.gameRoot.empty()) StartSearch();
        while (g.searching) {
            PollBackgroundWork(false);
            if (g.searching) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::puts(g.gameRoot.empty() ? "Game not found" : U8(g.gameRoot).c_str());
        return g.gameRoot.empty() ? 1 : 0;
    }
    return RunApp();
}
#endif
