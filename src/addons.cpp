#include "addons.hpp"
#include "gmod_finder.hpp"

#include <algorithm>
#include <fstream>
#include <set>

namespace gmod::addons {
namespace fs = std::filesystem;
namespace {
std::string numeric(std::string value) {
    if (value.empty() || value.size() > 20 || value.find_first_not_of("0123456789") != value.npos)
        return {};
    return value;
}

// Only read the bounded prefix of a GMA header, never the addon payload.
std::string title(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    char header[21];
    if (!in.read(header, sizeof(header)) || std::string_view(header, 4) != "GMAD" ||
        header[4] < 1 || header[4] > 3) return {};
    if (header[4] > 1) {
        // Required content is a sequence of null-terminated strings and an empty string.
        bool start = true;
        for (int i = 0; ; ++i) {
            char c;
            if (i >= 4096 || !in.get(c)) return {};
            if (!c && start) break;
            start = !c;
        }
    }
    char name[512];
    if (!in.getline(name, sizeof(name), '\0') || in.eof()) return {};
    std::string result(name);
    for (auto& c : result) if (static_cast<unsigned char>(c) < 32) c = ' ';
    return result;
}

template<class Callback>
void entries(const fs::path& dir, Callback visit) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code error;
        if (it->is_directory(error)) visit(it->path(), true);
        else if (it->is_regular_file(error)) visit(it->path(), false);
    }
}
} // namespace
// The VRMod native modules are installed outside garrysmod/addons.
// Never move shared OpenVR libraries or unrelated files from bin.
std::vector<fs::path> vrmod_files(const fs::path& game) {
    std::vector<fs::path> paths;
    if (!game.is_absolute()) return paths;
    auto content = game / "garrysmod";
    auto plain = [](const fs::path& path, bool directory) {
        std::error_code ec;
        auto status = fs::symlink_status(path, ec);
#ifdef _WIN32
        if (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) return false;
#endif
        return directory ? fs::is_directory(status) : fs::is_regular_file(status);
    };
    if (!plain(content, true)) return paths;
    for (auto dir : {content / "lua/bin", content / "bin"}) {
        if (!plain(dir.parent_path(), true) || !plain(dir, true)) continue;
        for (auto prefix : {"gmcl_vrmod_", "gmcl_vrmod_xr_"}) {
            for (auto platform : {"win32", "win64", "linux", "linux32", "linux64"}) {
                auto path = dir / (std::string(prefix) + platform + ".dll");
                if (plain(path, false)) paths.push_back(path);
            }
        }
    }
    if (plain(content / "data", true) && plain(content / "data/vrmod", true))
        paths.push_back(content / "data/vrmod");
    return paths;
}

bool needs_install(const Entry& entry) {
    return !entry.folder && !entry.id.empty() && (entry.source == Source::cache ||
        entry.source == Source::steamcmd || (entry.source == Source::local &&
        detail::named(entry.path.parent_path(), "addons")));
}

const char* label(Source source) {
    switch (source) {
        case Source::local: return "Local";
        case Source::workshop: return "Workshop";
        case Source::cache: return "GMod cache";
        case Source::steamcmd: return "SteamCMD";
        case Source::vrmod: return "VRMod";
    }
    return "";
}

std::vector<Entry> list(const fs::path& game, const fs::path& steamcmd) {
    std::vector<Entry> result;
    std::set<std::string> seen;
    auto scan = [&](const fs::path& dir, Source source, const std::string& workshopId = {}) {
        entries(dir, [&](const fs::path& file, bool folder) {
            std::error_code ec;
            if (folder) {
                if (source != Source::local || file.filename().native().front() == '.') return;
                if (detail::named(file, "gma") || detail::named(dir, "gma")) return;
                result.push_back({file, file.filename().u8string(), {}, source, 0, true});
                return;
            }
            if (!detail::named(file.extension(), ".gma")) return;
            auto size = fs::file_size(file, ec);
            if (ec || size == 0) return;
            auto stem = file.stem().u8string();
            std::string id = workshopId;
            if (source == Source::local && stem.compare(0, 4, "pgl_") == 0) id = numeric(stem.substr(4));
            else if (id.empty()) id = numeric(stem);
            if (!id.empty() && !seen.insert(id).second) return;
            auto name = title(file);
            result.push_back({file, name.empty() ? stem : name, id, source, size, false});
        });
    };
    auto library = [&](const fs::path& apps, Source source) {
        entries(apps / "workshop/content/4000", [&](const fs::path& item, bool folder) {
            if (!folder) return;
            auto id = numeric(item.filename().u8string());
            if (!id.empty()) scan(item, source, id);
        });
    };
    // Prefer a local installation over Workshop and cached copies of the same ID.
    if (game.is_absolute()) {
        const auto modules = vrmod_files(game);
        if (!modules.empty()) {
            std::uintmax_t bytes = 0;
            for (const auto& file : modules) {
                std::error_code ec;
                auto size = fs::file_size(file, ec);
                if (!ec) bytes += size;
            }
            result.push_back({modules.front(), "VRMod modules and settings", {}, Source::vrmod, bytes, false});
        }
        scan(game / "garrysmod/addons/gma", Source::local);
        scan(game / "garrysmod/addons", Source::local);
        const auto apps = game.parent_path().parent_path();
        if (detail::named(apps, "steamapps")) library(apps, Source::workshop);
        scan(game / "garrysmod/cache/workshop", Source::cache);
    }
    if (steamcmd.is_absolute()) library(steamcmd.parent_path() / "steamapps", Source::steamcmd);
    std::sort(result.begin(), result.end(), [](const Entry& a, const Entry& b) {
        return a.name != b.name ? a.name < b.name : a.path < b.path;
    });
    return result;
}
} // namespace gmod::addons
