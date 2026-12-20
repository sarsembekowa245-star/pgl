// GMod Launcher & Workshop Manager
//
// Launcher for a legitimately owned Garry's Mod installation. Steam is used to
// start the game and to download Workshop content; this app browses Workshop
// pages, shows subscribed items and manages local addons.
//
// Build with CMake + MSVC or MinGW (see README.md).

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef _WIN32_IE
#define _WIN32_IE 0x0600
#endif

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

// ---------------------------------------------------------------- data

struct WorkshopItem {
    std::wstring id;
    std::wstring title;
    fs::path path;
};

struct LocalAddon {
    std::wstring title;
    fs::path path;
    bool enabled = true;
    bool isDirectory = false;
};

// ---------------------------------------------------------------- globals

HINSTANCE g_hInstance = nullptr;
HWND g_hMain = nullptr;
HWND g_hTab = nullptr;
HFONT g_font = nullptr;

HWND g_hLaunchPath = nullptr;
HWND g_hLaunchButton = nullptr;

HWND g_hSearchEdit = nullptr;
HWND g_hWorkshopList = nullptr;

HWND g_hLocalList = nullptr;

std::vector<HWND> g_launchCtrls;
std::vector<HWND> g_workshopCtrls;
std::vector<HWND> g_localCtrls;

fs::path g_gmodPath;     // ...\GarrysMod\garrysmod
fs::path g_gmodLibrary;  // Steam library that contains the game

std::vector<WorkshopItem> g_items;
std::vector<LocalAddon> g_addons;

// ---------------------------------------------------------------- ids

enum : int {
    ID_TAB = 100,
    ID_LAUNCH_GAME,
    ID_OPEN_GAME_DIR,
    ID_REFRESH_LAUNCH,
    ID_SEARCH_EDIT,
    ID_SEARCH_BTN,
    ID_OPEN_WORKSHOP,
    ID_REFRESH_WORKSHOP_LIST,
    ID_WORKSHOP_LIST,
    ID_OPEN_ITEM_PAGE,
    ID_OPEN_ITEM_DIR,
    ID_LOCAL_LIST,
    ID_ENABLE_ADDON,
    ID_DISABLE_ADDON,
    ID_OPEN_ADDONS_DIR,
    ID_REFRESH_LOCAL
};

// ---------------------------------------------------------------- helpers

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::string UrlEncode(const std::string& s) {
    static const wchar_t* hex = L"0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back((char)hex[c >> 4]);
            out.push_back((char)hex[c & 0x0F]);
        }
    }
    return out;
}

void OpenUrl(const std::wstring& url) {
    ShellExecuteW(g_hMain, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void OpenFolder(const fs::path& folder) {
    if (folder.empty()) return;
    ShellExecuteW(g_hMain, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::wstring GetSteamPathFromRegistry() {
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath",
                     RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS) {
        std::wstring p = buf;
        std::replace(p.begin(), p.end(), L'/', L'\\');
        return p;
    }
    return {};
}

// Returns all quoted strings from a VDF file with backslash escapes resolved.
std::vector<std::string> ExtractQuotedStrings(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] != '"') {
            ++i;
            continue;
        }
        ++i;
        std::string v;
        while (i < s.size() && s[i] != '"') {
            if (s[i] == '\\' && i + 1 < s.size()) {
                ++i;
                v.push_back(s[i]);
            } else {
                v.push_back(s[i]);
            }
            ++i;
        }
        ++i;  // closing quote
        out.push_back(std::move(v));
    }
    return out;
}

void DetectGmod() {
    g_gmodPath.clear();
    g_gmodLibrary.clear();

    std::wstring steam = GetSteamPathFromRegistry();
    std::vector<fs::path> libraries;
    if (!steam.empty()) libraries.emplace_back(steam);

    if (!steam.empty()) {
        std::ifstream in(fs::path(steam) / L"steamapps" / L"libraryfolders.vdf", std::ios::binary);
        if (in) {
            std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            for (const std::string& q : ExtractQuotedStrings(content)) {
                std::wstring w = Utf8ToWide(q);
                if (w.empty()) continue;
                std::error_code ec;
                fs::path p(w);
                if (fs::is_directory(p, ec) && fs::exists(p / L"steamapps", ec)) {
                    libraries.push_back(p);
                }
            }
        }
    }

    for (const fs::path& lib : libraries) {
        fs::path candidate = lib / L"steamapps" / L"common" / L"GarrysMod" / L"garrysmod";
        std::error_code ec;
        if (fs::is_directory(candidate, ec)) {
            g_gmodPath = candidate;
            g_gmodLibrary = lib;
            return;
        }
    }
}

// ---------------------------------------------------------------- GMA parsing

std::string ReadCString(std::istream& in) {
    std::string s;
    char c = 0;
    while (in.get(c) && c != '\0') s.push_back(c);
    return s;
}

bool ParseGmaTitle(const fs::path& file, std::wstring& title) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;

    char magic[4] = {};
    in.read(magic, 4);
    if (in.gcount() != 4 || std::string(magic, 4) != "GMAD") return false;

    // version (1 byte), steamid (8), timestamp (8)
    in.seekg(1 + 8 + 8, std::ios::cur);

    // required content entries, each a null-terminated string, terminated by 0
    while (true) {
        std::streampos pos = in.tellg();
        char c = 0;
        if (!in.get(c)) return false;
        if (c == '\0') break;
        in.seekg(pos);
        ReadCString(in);
    }

    std::string t = ReadCString(in);
    if (t.empty()) return false;
    title = Utf8ToWide(t);
    return !title.empty();
}

bool AddonJsonTitle(const fs::path& dir, std::wstring& title) {
    std::ifstream in(dir / L"addon.json", std::ios::binary);
    if (!in) return false;
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    size_t pos = s.find("\"title\"");
    if (pos == std::string::npos) return false;
    pos = s.find(':', pos);
    if (pos == std::string::npos) return false;
    pos = s.find('"', pos);
    if (pos == std::string::npos) return false;
    ++pos;

    std::string val;
    bool escaped = false;
    for (; pos < s.size(); ++pos) {
        char c = s[pos];
        if (escaped) {
            val.push_back(c);
            escaped = false;
        } else if (c == '\\') {
            escaped = true;
        } else if (c == '"') {
            break;
        } else {
            val.push_back(c);
        }
    }
    title = Utf8ToWide(val);
    return !title.empty();
}

fs::path FindGma(const fs::path& dir, int depth = 2) {
    std::error_code ec;
    if (depth < 0) return {};

    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (it->is_regular_file(fileEc) && it->path().extension() == L".gma") {
            return it->path();
        }
    }
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code dirEc;
        if (it->is_directory(dirEc)) {
            fs::path found = FindGma(it->path(), depth - 1);
            if (!found.empty()) return found;
        }
    }
    return {};
}

// ---------------------------------------------------------------- list helpers

void AddRow(HWND list, int index, const std::vector<std::wstring>& cols) {
    if (cols.empty()) return;
    LVITEMW item = {};
    item.mask = LVIF_TEXT;
    item.iItem = index;
    item.iSubItem = 0;
    item.pszText = const_cast<LPWSTR>(cols[0].c_str());
    ListView_InsertItem(list, &item);
    for (size_t c = 1; c < cols.size(); ++c) {
        ListView_SetItemText(list, index, (int)c, const_cast<LPWSTR>(cols[c].c_str()));
    }
}

// ---------------------------------------------------------------- refreshes

void RefreshWorkshop() {
    ListView_DeleteAllItems(g_hWorkshopList);
    g_items.clear();

    if (g_gmodLibrary.empty()) return;

    fs::path dir = g_gmodLibrary / L"steamapps" / L"workshop" / L"content" / L"4000";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;

    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code dirEc;
        if (!it->is_directory(dirEc)) continue;

        std::wstring id = it->path().filename().wstring();
        if (id.empty() || id.find_first_not_of(L"0123456789") != std::wstring::npos) continue;

        WorkshopItem item;
        item.id = id;
        item.path = it->path();

        fs::path gma = FindGma(item.path);
        if (!gma.empty()) ParseGmaTitle(gma, item.title);
        if (item.title.empty()) AddonJsonTitle(item.path, item.title);
        if (item.title.empty()) item.title = L"Аддон " + id;

        g_items.push_back(std::move(item));
    }

    std::sort(g_items.begin(), g_items.end(),
              [](const WorkshopItem& a, const WorkshopItem& b) { return a.title < b.title; });

    for (size_t i = 0; i < g_items.size(); ++i) {
        AddRow(g_hWorkshopList, (int)i, {g_items[i].title, g_items[i].id});
    }
}

void CollectLocal(const fs::path& dir, bool enabled) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return;

    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path p = it->path();
        std::error_code typeEc;

        if (it->is_regular_file(typeEc)) {
            if (p.extension() != L".gma") continue;
            LocalAddon addon;
            addon.path = p;
            addon.enabled = enabled;
            addon.isDirectory = false;
            if (!ParseGmaTitle(p, addon.title)) addon.title = p.stem().wstring();
            g_addons.push_back(std::move(addon));
        } else if (it->is_directory(typeEc)) {
            LocalAddon addon;
            addon.path = p;
            addon.enabled = enabled;
            addon.isDirectory = true;
            if (!AddonJsonTitle(p, addon.title)) addon.title = p.filename().wstring();
            g_addons.push_back(std::move(addon));
        }
    }
}

void RefreshLocal() {
    ListView_DeleteAllItems(g_hLocalList);
    g_addons.clear();

    if (g_gmodPath.empty()) return;

    CollectLocal(g_gmodPath / L"addons", true);
    CollectLocal(g_gmodPath / L"addons_disabled", false);

    std::sort(g_addons.begin(), g_addons.end(),
              [](const LocalAddon& a, const LocalAddon& b) { return a.title < b.title; });

    for (size_t i = 0; i < g_addons.size(); ++i) {
        AddRow(g_hLocalList, (int)i,
               {g_addons[i].title,
                g_addons[i].enabled ? L"Включён" : L"Отключён",
                g_addons[i].isDirectory ? L"Папка" : L"GMA"});
    }
}

void UpdateLaunchInfo() {
    std::wstring text;
    if (g_gmodPath.empty()) {
        text = L"Garry's Mod не найден. Установите игру через Steam.";
    } else {
        text = L"Garry's Mod: " + g_gmodPath.wstring();
    }
    SetWindowTextW(g_hLaunchPath, text.c_str());
    if (g_hLaunchButton) EnableWindow(g_hLaunchButton, !g_gmodPath.empty());
}

void RefreshAll() {
    DetectGmod();
    UpdateLaunchInfo();
    RefreshWorkshop();
    RefreshLocal();
}

// ---------------------------------------------------------------- actions

void LaunchGame() {
    if (g_gmodPath.empty()) {
        MessageBoxW(g_hMain, L"Garry's Mod не найден. Установите игру через Steam.",
                    L"GMod Launcher", MB_ICONWARNING);
        return;
    }
    // Steam checks ownership and starts the game.
    OpenUrl(L"steam://rungameid/4000");
}

void SearchWorkshop() {
    wchar_t buf[512] = {};
    GetWindowTextW(g_hSearchEdit, buf, 511);

    std::wstring url = L"https://steamcommunity.com/workshop/browse/?appid=4000";
    if (buf[0] != L'\0') {
        url += L"&searchtext=" + Utf8ToWide(UrlEncode(WideToUtf8(buf)));
    }
    OpenUrl(url);
}

int SelectedWorkshopIndex() {
    int sel = ListView_GetNextItem(g_hWorkshopList, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= (int)g_items.size()) return -1;
    return sel;
}

void OpenSelectedWorkshopPage() {
    int sel = SelectedWorkshopIndex();
    if (sel < 0) return;
    OpenUrl(L"steam://url/CommunityFilePage/" + g_items[sel].id);
}

void OpenSelectedWorkshopFolder() {
    int sel = SelectedWorkshopIndex();
    if (sel < 0) return;
    OpenFolder(g_items[sel].path);
}

int SelectedLocalIndex() {
    int sel = ListView_GetNextItem(g_hLocalList, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= (int)g_addons.size()) return -1;
    return sel;
}

void MoveSelectedAddon(bool enable) {
    int sel = SelectedLocalIndex();
    if (sel < 0) return;

    const LocalAddon addon = g_addons[sel];
    if (addon.enabled == enable) return;

    fs::path targetDir = g_gmodPath / (enable ? L"addons" : L"addons_disabled");
    std::error_code ec;
    fs::create_directories(targetDir, ec);

    fs::path target = targetDir / addon.path.filename();
    int n = 2;
    while (fs::exists(target, ec)) {
        std::wstring stem = addon.path.stem().wstring();
        std::wstring ext = addon.path.extension().wstring();
        target = targetDir / (stem + L" (" + std::to_wstring(n) + L")" + ext);
        ++n;
    }

    fs::rename(addon.path, target, ec);
    if (ec) {
        std::wstring msg = L"Не удалось переместить аддон:\n" + Utf8ToWide(ec.message());
        MessageBoxW(g_hMain, msg.c_str(), L"GMod Launcher", MB_ICONERROR);
    }
    RefreshLocal();
}

void ToggleSelectedAddon() {
    int sel = SelectedLocalIndex();
    if (sel < 0) return;
    MoveSelectedAddon(!g_addons[sel].enabled);
}

// ---------------------------------------------------------------- UI

HWND MakeButton(HWND parent, const wchar_t* text, int id, int x, int y, int w, int h,
                std::vector<HWND>& group) {
    HWND hwnd = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                               x, y, w, h, parent, (HMENU)(INT_PTR)id, g_hInstance, nullptr);
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)g_font, TRUE);
    group.push_back(hwnd);
    return hwnd;
}

HWND MakeStatic(HWND parent, const wchar_t* text, int x, int y, int w, int h,
                std::vector<HWND>& group) {
    HWND hwnd = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                               x, y, w, h, parent, nullptr, g_hInstance, nullptr);
    SendMessageW(hwnd, WM_SETFONT, (WPARAM)g_font, TRUE);
    group.push_back(hwnd);
    return hwnd;
}

HWND MakeList(HWND parent, int id, int x, int y, int w, int h, std::vector<HWND>& group,
              const std::vector<std::pair<const wchar_t*, int>>& columns) {
    HWND list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                               WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL |
                                   LVS_SHOWSELALWAYS,
                               x, y, w, h, parent, (HMENU)(INT_PTR)id, g_hInstance, nullptr);
    ListView_SetExtendedListViewStyle(
        list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    SendMessageW(list, WM_SETFONT, (WPARAM)g_font, TRUE);

    for (size_t i = 0; i < columns.size(); ++i) {
        LVCOLUMNW col = {};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = const_cast<LPWSTR>(columns[i].first);
        col.cx = columns[i].second;
        col.iSubItem = (int)i;
        ListView_InsertColumn(list, (int)i, &col);
    }
    group.push_back(list);
    return list;
}

void ShowTab(int index) {
    const std::vector<std::vector<HWND>*> groups = {&g_launchCtrls, &g_workshopCtrls,
                                                    &g_localCtrls};
    for (size_t i = 0; i < groups.size(); ++i) {
        for (HWND h : *groups[i]) {
            ShowWindow(h, (int)i == index ? SW_SHOW : SW_HIDE);
        }
    }
}

void CreateUi(HWND hwnd) {
    g_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    g_hTab = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                             10, 10, 880, 540, hwnd, (HMENU)(INT_PTR)ID_TAB, g_hInstance,
                             nullptr);
    SendMessageW(g_hTab, WM_SETFONT, (WPARAM)g_font, TRUE);

    TCITEMW tab = {};
    tab.mask = TCIF_TEXT;
    tab.pszText = const_cast<LPWSTR>(L"Запуск");
    TabCtrl_InsertItem(g_hTab, 0, &tab);
    tab.pszText = const_cast<LPWSTR>(L"Мастерская");
    TabCtrl_InsertItem(g_hTab, 1, &tab);
    tab.pszText = const_cast<LPWSTR>(L"Локальные аддоны");
    TabCtrl_InsertItem(g_hTab, 2, &tab);

    // ---- launch tab
    g_hLaunchPath = MakeStatic(hwnd, L"Поиск Garry's Mod...", 30, 80, 840, 50, g_launchCtrls);
    g_hLaunchButton = MakeButton(hwnd, L"Запустить Garry's Mod", ID_LAUNCH_GAME, 30, 140, 220,
                                 32, g_launchCtrls);
    MakeButton(hwnd, L"Открыть папку игры", ID_OPEN_GAME_DIR, 270, 140, 200, 32, g_launchCtrls);
    MakeButton(hwnd, L"Обновить", ID_REFRESH_LAUNCH, 490, 140, 120, 32, g_launchCtrls);

    // ---- workshop tab
    g_hSearchEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                    WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 30, 62, 300, 26,
                                    hwnd, (HMENU)(INT_PTR)ID_SEARCH_EDIT, g_hInstance, nullptr);
    SendMessageW(g_hSearchEdit, WM_SETFONT, (WPARAM)g_font, TRUE);
    g_workshopCtrls.push_back(g_hSearchEdit);

    MakeButton(hwnd, L"Найти", ID_SEARCH_BTN, 340, 62, 90, 26, g_workshopCtrls);
    MakeButton(hwnd, L"Открыть мастерскую", ID_OPEN_WORKSHOP, 440, 62, 180, 26,
               g_workshopCtrls);
    MakeButton(hwnd, L"Обновить установленные", ID_REFRESH_WORKSHOP_LIST, 630, 62, 220, 26,
               g_workshopCtrls);

    MakeStatic(hwnd, L"Установленные из Мастерской аддоны:", 30, 100, 500, 20,
               g_workshopCtrls);

    g_hWorkshopList = MakeList(hwnd, ID_WORKSHOP_LIST, 30, 124, 840, 340, g_workshopCtrls,
                               {{L"Название", 620}, {L"ID", 190}});

    MakeButton(hwnd, L"Открыть страницу", ID_OPEN_ITEM_PAGE, 30, 480, 180, 30,
               g_workshopCtrls);
    MakeButton(hwnd, L"Открыть папку", ID_OPEN_ITEM_DIR, 220, 480, 150, 30, g_workshopCtrls);

    // ---- local addons tab
    g_hLocalList = MakeList(hwnd, ID_LOCAL_LIST, 30, 62, 840, 400, g_localCtrls,
                            {{L"Название", 540}, {L"Статус", 150}, {L"Тип", 120}});

    MakeButton(hwnd, L"Включить", ID_ENABLE_ADDON, 30, 480, 130, 30, g_localCtrls);
    MakeButton(hwnd, L"Отключить", ID_DISABLE_ADDON, 170, 480, 130, 30, g_localCtrls);
    MakeButton(hwnd, L"Открыть папку", ID_OPEN_ADDONS_DIR, 310, 480, 150, 30, g_localCtrls);
    MakeButton(hwnd, L"Обновить", ID_REFRESH_LOCAL, 470, 480, 120, 30, g_localCtrls);

    ShowTab(0);
}

void HandleCommand(int id) {
    switch (id) {
        case ID_LAUNCH_GAME:
            LaunchGame();
            break;
        case ID_OPEN_GAME_DIR:
            if (!g_gmodPath.empty()) OpenFolder(g_gmodPath);
            break;
        case ID_REFRESH_LAUNCH:
            RefreshAll();
            break;
        case ID_SEARCH_BTN:
            SearchWorkshop();
            break;
        case ID_OPEN_WORKSHOP:
            OpenUrl(L"https://steamcommunity.com/app/4000/workshop/");
            break;
        case ID_REFRESH_WORKSHOP_LIST:
            RefreshWorkshop();
            break;
        case ID_OPEN_ITEM_PAGE:
            OpenSelectedWorkshopPage();
            break;
        case ID_OPEN_ITEM_DIR:
            OpenSelectedWorkshopFolder();
            break;
        case ID_ENABLE_ADDON:
            MoveSelectedAddon(true);
            break;
        case ID_DISABLE_ADDON:
            MoveSelectedAddon(false);
            break;
        case ID_OPEN_ADDONS_DIR:
            if (!g_gmodPath.empty()) OpenFolder(g_gmodPath / L"addons");
            break;
        case ID_REFRESH_LOCAL:
            RefreshLocal();
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------- window procedure

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            g_hMain = hwnd;
            CreateUi(hwnd);
            RefreshAll();
            return 0;

        case WM_COMMAND:
            HandleCommand(LOWORD(wParam));
            return 0;

        case WM_NOTIFY: {
            auto* nm = (NMHDR*)lParam;
            if (nm->hwndFrom == g_hTab && nm->code == TCN_SELCHANGE) {
                ShowTab(TabCtrl_GetCurSel(g_hTab));
                return 0;
            }
            if (nm->hwndFrom == g_hWorkshopList && nm->code == NM_DBLCLK) {
                OpenSelectedWorkshopPage();
                return 0;
            }
            if (nm->hwndFrom == g_hLocalList && nm->code == NM_DBLCLK) {
                ToggleSelectedAddon();
                return 0;
            }
            break;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
    g_hInstance = hInstance;
    SetProcessDPIAware();

    INITCOMMONCONTROLSEX icc = {};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"GmodLauncherWindow";

    if (!RegisterClassExW(&wc)) return 1;

    RECT rc = {0, 0, 920, 600};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&rc, style, FALSE);

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"GMod Launcher & Workshop Manager",
                               style, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
                               rc.bottom - rc.top, nullptr, nullptr, hInstance, nullptr);
    if (!hwnd) return 1;

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
