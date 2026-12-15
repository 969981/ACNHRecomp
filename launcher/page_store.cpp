// The Mod Store page (mod_store.h): a window over the Mods window that lists the store's mods, with search, sorting,
// a details view, and Install / Update.
//
// Nothing here waits on the network in a frame: the index, the thumbnails and a mod's zip are fetched on threads of
// their own (desktop.cpp's download_https, curl as the update check uses it), and the frame only reads what they
// left. The index is cached on disk (<launcher settings folder>/mod-store/), so the store opens at once and still
// shows its list offline. Installing: the zip is downloaded and checked on the thread (verify_zip); the import into
// mods/ (mod_manager, the same as the Mods page's "Import zip") runs in the frame, as the Mods page's own imports do:
// a store mod is at most a few MB of text.
#include "launcher.h"
#include "mod_store.h"
#include "ui/theme.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>
#include <unordered_map>

#include "imgui.h"

#include "mod_manager.h"
#include "ui/i18n.h"

namespace launcher::store {

namespace {

namespace fs = std::filesystem;
using nx::ui::tr;
using nx::ui::trf;

fs::path p8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string s8(const fs::path& p) {
    auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

// The launcher's colours (pages.cpp): Project Dodo's (ui/theme.h).
constexpr unsigned rgb(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }
const unsigned kInk = nx::ui::kThemeInk, kInkSoft = nx::ui::kThemeInkSoft, kSand = nx::ui::kThemeSand;
const unsigned kSandDeep = nx::ui::kThemeSandDeep, kBoard = nx::ui::kThemeBoard, kGreen = nx::ui::kThemeLeaf;
const unsigned kLeafDeep = nx::ui::kThemeLeafDeep, kLeafPale = nx::ui::kThemeLeafPale, kMint = nx::ui::kThemeLagoon;
const unsigned kOrange = nx::ui::kThemeBell, kRed = nx::ui::kThemeCoral, kBlue = rgb(92, 172, 222);
const unsigned kWhite = rgb(255, 255, 255), kPurple = rgb(166, 138, 214), kYellow = nx::ui::kThemeSun;

ImVec4 col4(unsigned c) { return ImGui::ColorConvertU32ToFloat4(c); }

// ---- the jobs' shared state -------------------------------------------------------------------------------------

enum class Stage { Idle, Downloading, Checking, Ready, Failed };

struct Install {
    Stage stage = Stage::Idle;
    Entry entry;
    std::string zip, work, error;  // Ready: the checked zip in its work folder
};

struct Shared {
    std::mutex lock;
    // the index
    bool fetching = false, fetched = false, fetch_ok = false;
    Index fetched_index;
    std::string fetch_error;
    // the thumbnails decoded and waiting to be made textures (key -> picture, nullptr when it failed)
    std::vector<std::pair<std::string, SDL_Surface*>> thumbs_ready;
    bool thumbs_running = false;
    // the install
    Install install;
};

// Shared by the threads; never freed (a thread may outlive the window at exit).
Shared& shared() {
    static Shared* s = new Shared;
    return *s;
}

fs::path cache_dir() {
    fs::path ini = p8(launcher_ini_path());
    return ini.parent_path() / "mod-store";
}

// A file of the store: an https address through curl, or, for a test index on disk, a file:// path copied.
bool fetch(const std::string& url, const fs::path& out, int seconds, uint64_t max_bytes) {
    std::error_code ec;
    fs::create_directories(out.parent_path(), ec);
    fs::remove(out, ec);
    if (url.rfind("file://", 0) == 0) {
        const fs::path src = p8(url.substr(7));
        if (!fs::is_regular_file(src, ec) || fs::file_size(src, ec) > max_bytes) return false;
        return fs::copy_file(src, out, fs::copy_options::overwrite_existing, ec) && !ec;
    }
    if (!download_https(url, s8(out), seconds, max_bytes)) return false;
    return fs::is_regular_file(out, ec) && fs::file_size(out, ec) <= max_bytes;
}

std::string read_text(const fs::path& p, uint64_t limit) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return "";
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return s.size() <= limit ? s : std::string();
}

// ---- the page's own state (the frame's thread) -----------------------------------------------------------------

bool g_open = false, g_open_requested = false;
double g_opened_at = 0;
Index g_index;                 // what the list shows
bool g_have_index = false;     // from the cache or the network
bool g_offline = false;        // the last fetch failed
std::string g_cache_date;      // when the shown list was built (the index's generated_at)
std::string g_url;             // the index URL the list came from
std::map<std::string, Installed> g_installed;
std::string g_installed_root;  // the data root g_installed was read for
char g_search[96] = "";
int g_sort = 0;                // 0 likes, 1 downloads, 2 newest
std::string g_detail;          // the id shown in the details view, "" for the list
std::string g_notice;          // the last install: done, or why it failed (shown as the status line)
bool g_notice_ok = false;
bool g_script_off = false;  // the last update turned a script mod off: the notice says to turn it on again
struct Thumb {
    SDL_Texture* tex = nullptr;
    int w = 0, h = 0;
    bool failed = false;
};
std::unordered_map<std::string, Thumb> g_thumbs;  // by "<id>-<version>"
std::string g_thumbs_for;                         // the generated_at the thumbnail thread last ran for

float S(const Host& h, float v) { return v * h.scale; }

std::string thumb_key(const Entry& e) { return e.id + "-" + e.version; }

void start_fetch() {
    Shared& sh = shared();
    {
        std::lock_guard lk(sh.lock);
        if (sh.fetching) return;
        sh.fetching = true, sh.fetched = false;
    }
    // Settings and paths read here, in the frame: launcher.ini and SDL's folders aren't for other threads.
    std::thread([url = index_url(), dir = cache_dir()] {
        Shared& sh = shared();
        const fs::path part = dir / "index.json.part";
        Index idx;
        std::string err;
        bool ok = fetch(url, part, 20, kMaxIndexBytes);
        if (!ok) err = "download";
        else ok = parse_index(read_text(part, kMaxIndexBytes), url, idx, &err);
        std::error_code ec;
        if (ok) {
            fs::rename(part, dir / "index.json", ec);
            std::ofstream(dir / "index.url", std::ios::binary) << url;
        } else {
            fs::remove(part, ec);
        }
        for (const std::string& r : idx.refused) std::fprintf(stderr, "mod store: left out %s\n", r.c_str());
        std::lock_guard lk(sh.lock);
        sh.fetching = false, sh.fetched = true, sh.fetch_ok = ok, sh.fetched_index = std::move(idx), sh.fetch_error = err;
    }).detach();
}

// The cached index, if it was fetched from the URL in use.
void load_cache() {
    const fs::path dir = cache_dir();
    const std::string url = index_url();
    if (read_text(dir / "index.url", 4096) != url) return;
    Index idx;
    if (parse_index(read_text(dir / "index.json", kMaxIndexBytes), url, idx)) {
        g_index = std::move(idx), g_have_index = true, g_url = url, g_cache_date = g_index.generated_at;
    }
}

// A PNG of at most 1024x1024 pixels, decoded (SDL 3.4's loader); its size is read from its header first, so a small
// file that claims a huge picture is never decoded.
SDL_Surface* load_png(const fs::path& file) {
    const std::string head = read_text(file, kMaxThumbBytes).substr(0, 24);
    if (head.size() < 24 || head.compare(0, 8, "\x89PNG\r\n\x1a\n") != 0 || head.compare(12, 4, "IHDR") != 0) return nullptr;
    auto be32 = [&](size_t at) {
        return uint32_t(uint8_t(head[at])) << 24 | uint32_t(uint8_t(head[at + 1])) << 16 |
               uint32_t(uint8_t(head[at + 2])) << 8 | uint32_t(uint8_t(head[at + 3]));
    };
    if (be32(16) == 0 || be32(20) == 0 || be32(16) > 1024 || be32(20) > 1024) return nullptr;
#if SDL_VERSION_ATLEAST(3, 4, 0)
    return SDL_LoadPNG(s8(file).c_str());
#else
    return nullptr;
#endif
}

// PNG thumbnails, one at a time on their own thread, cached as <id>-<version>.png.
void start_thumbs() {
    if (g_thumbs_for == g_index.generated_at + g_url) return;
    std::vector<std::pair<std::string, std::string>> todo;  // key, url
    for (const Entry& e : g_index.mods) {
        std::string u = e.thumbnail_url;
        for (char& c : u) c = char(std::tolower(static_cast<unsigned char>(c)));
        if (u.size() > 4 && u.compare(u.size() - 4, 4, ".png") == 0 && !g_thumbs.count(thumb_key(e)))
            todo.emplace_back(thumb_key(e), e.thumbnail_url);
    }
    Shared& sh = shared();
    {
        std::lock_guard lk(sh.lock);
        if (sh.thumbs_running) return;
        sh.thumbs_running = true;
    }
    g_thumbs_for = g_index.generated_at + g_url;
    std::thread([todo, dir = cache_dir() / "thumbs"] {
        Shared& sh = shared();
        for (const auto& [key, url] : todo) {
            const fs::path file = dir / (key + ".png");
            std::error_code ec;
            bool ok = fs::is_regular_file(file, ec);
            if (!ok) {
                ok = fetch(url, dir / (key + ".part"), 20, kMaxThumbBytes);
                if (ok) fs::rename(dir / (key + ".part"), file, ec), ok = !ec;
            }
            SDL_Surface* pic = ok ? load_png(file) : nullptr;
            std::lock_guard lk(sh.lock);
            sh.thumbs_ready.emplace_back(key, pic);
        }
        std::lock_guard lk(sh.lock);
        sh.thumbs_running = false;
    }).detach();
}

void make_textures(const Host& host) {
    std::vector<std::pair<std::string, SDL_Surface*>> ready;
    {
        Shared& sh = shared();
        std::lock_guard lk(sh.lock);
        ready.swap(sh.thumbs_ready);
    }
    SDL_Renderer* r = host.window ? SDL_GetRenderer(host.window) : nullptr;
    for (const auto& [key, pic] : ready) {
        Thumb& t = g_thumbs[key];
        t.failed = true;
        if (!pic) continue;
        if (r) t.tex = SDL_CreateTextureFromSurface(r, pic);
        if (t.tex) t.w = pic->w, t.h = pic->h, t.failed = false;
        SDL_DestroySurface(pic);
    }
}

void refresh_installed(const std::string& data_root) {
    g_installed = installed_mods(data_root);
    g_installed_root = data_root;
}

// A file name from the mod's name, so the imported mod is called as the store calls it ("Cozy Greetings").
std::string clean_name(const Entry& e) {
    std::string out;
    for (unsigned char c : e.name) {
        if (c < 0x20 || std::string_view("/\\:*?\"<>|,").find(char(c)) != std::string_view::npos) out += '-';
        else out += char(c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(0, 1);
    // Names Windows keeps for devices ("CON", "NUL"...) can't be file names: the id then.
    std::string up = out.substr(0, out.find('.'));
    for (char& c : up) c = char(std::toupper(static_cast<unsigned char>(c)));
    const bool device = up == "CON" || up == "PRN" || up == "AUX" || up == "NUL" ||
                        (up.size() == 4 && (up.rfind("COM", 0) == 0 || up.rfind("LPT", 0) == 0) && std::isdigit(static_cast<unsigned char>(up[3])));
    return out.empty() || out.size() > 80 || device ? e.id : out;
}

void start_install(const Entry& e) {
    Shared& sh = shared();
    {
        std::lock_guard lk(sh.lock);
        if (sh.install.stage == Stage::Downloading || sh.install.stage == Stage::Checking) return;
        sh.install = Install{Stage::Downloading, e, "", "", ""};
    }
    g_notice.clear();
    std::thread([e, work = cache_dir() / "downloads" / (e.id + "-" + e.version)] {
        Shared& sh = shared();
        std::error_code ec;
        fs::remove_all(work, ec);
        fs::create_directories(work, ec);
        const fs::path zip = work / (clean_name(e) + ".zip");
        std::string error;
        if (!fetch(e.zip_url, zip, 300, kMaxZipBytes)) {
            error = tr("launcher.store.err.download");
        } else {
            {
                std::lock_guard lk(sh.lock);
                sh.install.stage = Stage::Checking;
            }
            const std::string why = verify_zip(s8(zip), e);
            if (!why.empty()) error = trf("launcher.store.err.check", why);
        }
        if (!error.empty()) fs::remove_all(work, ec);
        std::lock_guard lk(sh.lock);
        sh.install.stage = error.empty() ? Stage::Ready : Stage::Failed;
        sh.install.zip = s8(zip), sh.install.work = s8(work), sh.install.error = error;
    }).detach();
}

// In the frame: the checked zip imported as the Mods page imports one; an update takes the place (and the on/off
// state) of the version it replaces.
void finish_install(const Host& host) {
    Install job;
    {
        Shared& sh = shared();
        std::lock_guard lk(sh.lock);
        if (sh.install.stage != Stage::Ready && sh.install.stage != Stage::Failed) return;
        job = sh.install;
        sh.install = Install{};
    }
    std::error_code ec;
    g_notice_ok = false;
    if (job.stage == Stage::Failed) {
        g_notice = trf("launcher.store.install_failed", job.error);
        return;
    }
    refresh_installed(host.data_root);
    const auto old = g_installed.find(job.entry.id);
    std::string id, err;
    bool had_exefs = false, off_failed = false;
    if (!nx::mod_manager::import_mod(host.data_root, job.zip, &id, &had_exefs, &err)) {
        g_notice = trf("launcher.store.install_failed", err);
    } else {
        // An update: the new files go into the old version's folder, which keeps its name, its place in game.mods
        // and whether it is on; the folder the import made is removed.
        if (old != g_installed.end() && old->second.local_id != id) {
            const fs::path keep = p8(nx::mod_manager::mod_folder(host.data_root, old->second.local_id));
            const fs::path made = p8(nx::mod_manager::mod_folder(host.data_root, id));
            // Everything the new version has (romfs/, a script mod's .luau files and metadata). The old file is set
            // aside first and only deleted once the new one is in its place; a failed step puts it back.
            bool moved = true, any = false;
            std::vector<fs::path> names;
            for (const auto& f : fs::directory_iterator(made, ec)) names.push_back(f.path().filename());
            for (const fs::path& n : names) {
                const fs::path to = keep / n, aside = keep / (n.string() + ".store-old");
                std::error_code e2;
                fs::remove_all(aside, e2);
                const bool had = fs::exists(to, e2);
                if (had) fs::rename(to, aside, e2);
                if (e2) { moved = false; continue; }
                fs::rename(made / n, to, e2);
                if (e2) {
                    if (had) fs::rename(aside, to, e2);
                    moved = false;
                    continue;
                }
                any = true;
                fs::remove_all(aside, e2);
            }
            // New code runs only with the player's yes: a script mod that was on is turned off, and turning it on again
            // in the Mods window asks, as for any script mod. Also after an update that stopped half way, as some of
            // its files may be in place.
            std::error_code e3;
            if (any && fs::exists(keep / "main.luau", e3))
                for (const auto& m : nx::mod_manager::list_mods(host.data_root))
                    if (m.id == old->second.local_id && m.enabled &&
                        !nx::mod_manager::set_enabled(host.data_root, m.id, false, nullptr))
                        off_failed = true;
            if (moved && !ec) nx::mod_manager::delete_mod(host.data_root, id, nullptr), id = old->second.local_id;
        }
        std::ofstream(p8(nx::mod_manager::mod_folder(host.data_root, id)) / kMarkerName, std::ios::binary)
            << marker_text(job.entry);
        {  // a script mod is never on by itself, new or updated: the notice says how to turn it on
            std::error_code e4;
            if (fs::exists(p8(nx::mod_manager::mod_folder(host.data_root, id)) / "main.luau", e4)) g_script_off = true;
        }
        if (off_failed)  // it couldn't be turned off: say so, rather than that it is off
            g_notice = trf("launcher.store.install_failed", "the updated script mod couldn't be turned off: turn it off "
                                                            "in Mods before you Play"), g_notice_ok = false;
        else
            g_notice = trf(g_script_off ? "launcher.store.script_off" : "launcher.store.install_ok", job.entry.name),
            g_notice_ok = true;
        g_script_off = false;
        if (host.toast) host.toast(g_notice);
    }
    fs::remove_all(p8(job.work), ec);
    refresh_installed(host.data_root);
    if (host.mods_changed) host.mods_changed();
}

// ---- drawing ----------------------------------------------------------------------------------------------------

std::string short_count(int64_t n) {
    char b[32];
    if (n >= 1000000) std::snprintf(b, sizeof b, "%.1fM", double(n) / 1e6);
    else if (n >= 10000) std::snprintf(b, sizeof b, "%lldk", (long long)(n / 1000));
    else if (n >= 1000) std::snprintf(b, sizeof b, "%.1fk", double(n) / 1e3);
    else std::snprintf(b, sizeof b, "%lld", (long long)n);
    return b;
}

std::string day(const std::string& iso) { return iso.size() >= 10 ? iso.substr(0, 10) : iso; }

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool matches(const Entry& e, const std::string& q) {
    if (q.empty()) return true;
    std::string hay = lower(e.name + " " + e.description + " " + e.author_name + " " + e.author_login + " " + e.kind);
    for (const std::string& t : e.tags) hay += " " + lower(t);
    return hay.find(lower(q)) != std::string::npos;
}

const char* kind_label(const std::string& k) {
    if (k == "nookkit") return tr("launcher.store.kind.nookkit");
    if (k == "config") return tr("launcher.store.kind.config");
    if (k == "luau") return tr("launcher.store.kind.luau");
    return tr("launcher.store.kind.link");
}

unsigned kind_color(const std::string& k) {
    return k == "nookkit" ? kGreen : k == "config" ? kBlue : k == "luau" ? kPurple : kOrange;
}

// A heart and a down arrow, drawn (the launcher's icon font has neither).
void heart(ImDrawList* dl, ImVec2 c, float r, unsigned col) {
    dl->AddCircleFilled(ImVec2(c.x - r * 0.5f, c.y - r * 0.25f), r * 0.55f, col, 16);
    dl->AddCircleFilled(ImVec2(c.x + r * 0.5f, c.y - r * 0.25f), r * 0.55f, col, 16);
    dl->AddTriangleFilled(ImVec2(c.x - r * 1.02f, c.y - r * 0.05f), ImVec2(c.x + r * 1.02f, c.y - r * 0.05f),
                          ImVec2(c.x, c.y + r * 0.95f), col);
}
void arrow(ImDrawList* dl, ImVec2 c, float r, unsigned col) {
    const float t = r * 0.32f;
    dl->AddLine(ImVec2(c.x, c.y - r * 0.9f), ImVec2(c.x, c.y + r * 0.4f), col, t);
    dl->AddTriangleFilled(ImVec2(c.x - r * 0.6f, c.y), ImVec2(c.x + r * 0.6f, c.y), ImVec2(c.x, c.y + r * 0.75f), col);
    dl->AddLine(ImVec2(c.x - r * 0.8f, c.y + r * 0.95f), ImVec2(c.x + r * 0.8f, c.y + r * 0.95f), col, t);
}

// Likes and downloads: "♥ 12   ↓ 340" at the cursor.
void stats(const Host& h, const Entry& e) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float lh = ImGui::GetTextLineHeight(), r = lh * 0.36f;
    ImVec2 p = ImGui::GetCursorScreenPos();
    heart(dl, ImVec2(p.x + r, p.y + lh * 0.5f), r, kRed);
    std::string likes = short_count(e.likes);
    dl->AddText(ImVec2(p.x + 2 * r + S(h, 5), p.y), kInk, likes.c_str());
    float x = p.x + 2 * r + S(h, 5) + ImGui::CalcTextSize(likes.c_str()).x + S(h, 16);
    arrow(dl, ImVec2(x + r, p.y + lh * 0.5f), r, kLeafDeep);
    std::string dls = short_count(e.downloads);
    dl->AddText(ImVec2(x + 2 * r + S(h, 5), p.y), kInk, dls.c_str());
    x += 2 * r + S(h, 5) + ImGui::CalcTextSize(dls.c_str()).x;
    ImGui::Dummy(ImVec2(x - p.x, lh));
}

void chip(const Host& h, const char* text, unsigned bg, unsigned fg) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetWindowFontScale(0.84f);
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 size(ts.x + S(h, 16), ts.y + S(h, 4));
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), bg, size.y * 0.5f);
    dl->AddText(ImVec2(p.x + S(h, 8), p.y + S(h, 2)), fg, text);
    ImGui::Dummy(size);
    ImGui::SetWindowFontScale(1.0f);
}

// The picture of a mod: its thumbnail, or its first letter on a colour of its kind.
void picture(const Host& h, const Entry& e, float size) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos(), q(p.x + size, p.y + size);
    auto it = g_thumbs.find(thumb_key(e));
    if (it != g_thumbs.end() && it->second.tex) {
        dl->AddImageRounded((ImTextureID)(intptr_t)it->second.tex, p, q, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, size * 0.18f);
    } else {
        const unsigned c = kind_color(e.kind);
        dl->AddRectFilled(p, q, (c & 0x00FFFFFF) | 0x55000000, size * 0.18f);
        char letter[8] = {0};
        const std::string& n = e.name;
        size_t len = n.empty() ? 0 : (static_cast<unsigned char>(n[0]) < 0x80 ? 1 : static_cast<unsigned char>(n[0]) < 0xE0 ? 2
                                                                           : static_cast<unsigned char>(n[0]) < 0xF0 ? 3 : 4);
        std::memcpy(letter, n.data(), std::min(len, n.size()));
        if (letter[0] >= 'a' && letter[0] <= 'z') letter[0] = char(letter[0] - 32);
        ImFont* f = h.title ? h.title : ImGui::GetFont();
        const float fs = size * 0.5f;
        const ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0, letter);
        dl->AddText(f, fs, ImVec2(p.x + (size - ts.x) * 0.5f, p.y + (size - ts.y) * 0.5f), kInk, letter);
    }
    dl->AddRect(p, q, kSandDeep, size * 0.18f, 0, S(h, 1.5f));
    ImGui::Dummy(ImVec2(size, size));
}

// The main action of a mod: Install, Update to x, Installed, a disabled Install with why, or the author's page.
struct Action {
    std::string label;
    unsigned color = kGreen;
    bool enabled = true;
    std::string why;  // shown under it
    enum { Install, External, Download, None } what = Install;
};

Action action_for(const Entry& e) {
    Action a;
    Install job;
    {
        Shared& sh = shared();
        std::lock_guard lk(sh.lock);
        job = sh.install;
    }
    if (e.kind == "link") {
        a.label = tr("launcher.store.external"), a.color = kOrange, a.what = Action::External;
        a.why = tr("launcher.store.external_hint");
        return a;
    }
    if (e.kind == "config") {
        a.label = tr("launcher.store.download"), a.color = kBlue, a.what = Action::Download;
        a.enabled = !e.release_url.empty(), a.why = tr("launcher.store.config_hint");
        return a;
    }
    if (!e.installable()) {
        a.label = tr("launcher.store.install"), a.enabled = false, a.what = Action::None;
        a.why = tr("launcher.store.luau_hint");
        return a;
    }
    if (job.entry.id == e.id && (job.stage == Stage::Downloading || job.stage == Stage::Checking || job.stage == Stage::Ready)) {
        a.label = tr(job.stage == Stage::Downloading ? "launcher.store.downloading" : "launcher.store.checking");
        a.enabled = false, a.what = Action::None;
        return a;
    }
    int mine[3];
    if (!e.min_dodo_version.empty() && parse_version(current_version(), mine) &&
        compare_versions(current_version(), e.min_dodo_version) < 0) {
        a.label = tr("launcher.store.install"), a.enabled = false, a.what = Action::None;
        a.why = trf("launcher.store.needs", e.min_dodo_version);
        return a;
    }
    auto it = g_installed.find(e.id);
    if (it != g_installed.end()) {
        if (compare_versions(e.version, it->second.version) > 0) {
            a.label = trf("launcher.store.update", e.version), a.color = kYellow;
        } else {
            a.label = tr("launcher.store.installed"), a.enabled = false, a.what = Action::None;
        }
        return a;
    }
    a.label = tr("launcher.store.install");
    return a;
}

void run_action(const Action& a, const Entry& e) {
    if (a.what == Action::Install) start_install(e);
    else if (a.what == Action::External) SDL_OpenURL(e.external_url.c_str());
    else if (a.what == Action::Download) SDL_OpenURL(e.release_url.c_str());
}

float button_w(const Host& h, const char* label) {
    return ImGui::CalcTextSize(label).x + S(h, 36);
}

bool btn(const Host& h, const char* label, unsigned color, bool enabled = true, float w = 0) {
    if (h.button) return h.button(label, color, enabled, w > 0 ? w : button_w(h, label));
    ImGui::BeginDisabled(!enabled);
    bool r = ImGui::Button(label, ImVec2(w, 0));
    ImGui::EndDisabled();
    return r && enabled;
}

// Text cut to `lines` lines of `width`, with "…" when cut.
std::string clip(const std::string& text, float width, int lines) {
    ImFont* f = ImGui::GetFont();
    const float fs = ImGui::GetFontSize();
    const float max_h = fs * float(lines) + 1;
    if (f->CalcTextSizeA(fs, FLT_MAX, width, text.c_str()).y <= max_h) return text;
    size_t lo = 0, hi = text.size();
    while (lo + 1 < hi) {
        size_t mid = (lo + hi) / 2;
        while (mid > lo && (static_cast<unsigned char>(text[mid]) & 0xC0) == 0x80) mid--;
        if (mid == lo) break;
        std::string t = text.substr(0, mid) + "…";
        (f->CalcTextSizeA(fs, FLT_MAX, width, t.c_str()).y <= max_h ? lo : hi) = mid;
    }
    return text.substr(0, lo) + "…";
}

void card(const Host& h, const Entry& e, float w, float height) {
    ImGui::PushID(e.id.c_str());
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(h, 12), S(h, 10)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(h, 14));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col4(kBoard));
    ImGui::BeginChild("card", ImVec2(w, height), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const float pic = S(h, 76);
    ImGui::BeginGroup();
    picture(h, e, pic);
    ImGui::EndGroup();
    ImGui::SameLine(0, S(h, 12));
    ImGui::BeginGroup();
    const float text_w = ImGui::GetContentRegionAvail().x;
    if (h.title) ImGui::PushFont(h.title);
    ImGui::SetWindowFontScale(0.62f);
    ImGui::TextUnformatted(clip(e.name, text_w, 1).c_str());
    ImGui::SetWindowFontScale(1.0f);
    if (h.title) ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_Text, col4(kInkSoft));
    ImGui::TextUnformatted(clip(trf("launcher.store.by", e.author_name.empty() ? e.author_login : e.author_name), text_w, 1).c_str());
    ImGui::PopStyleColor();
    chip(h, kind_label(e.kind), (kind_color(e.kind) & 0x00FFFFFF) | 0x50000000, kInk);
    auto inst = g_installed.find(e.id);
    if (inst != g_installed.end()) {
        ImGui::SameLine(0, S(h, 6));
        const bool newer = compare_versions(e.version, inst->second.version) > 0;
        chip(h, tr(newer ? "launcher.store.chip.update" : "launcher.store.installed"), newer ? kYellow : kLeafPale, kInk);
    }
    ImGui::EndGroup();
    ImGui::PushStyleColor(ImGuiCol_Text, col4(kInk));
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(clip(e.description, ImGui::GetContentRegionAvail().x, 2).c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    // The bottom line: stats on the left, the buttons on the right.
    const float fh = ImGui::GetFrameHeight();
    const float bottom = ImGui::GetWindowHeight() - S(h, 10) - fh - S(h, 4);
    if (ImGui::GetCursorPosY() < bottom) ImGui::SetCursorPosY(bottom);
    const float y = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(y + (fh - ImGui::GetTextLineHeight()) * 0.5f);
    stats(h, e);
    const Action a = action_for(e);
    const char* details = tr("launcher.store.details");
    const float bw = button_w(h, a.label.c_str()), dw = button_w(h, details);
    const float right = ImGui::GetWindowWidth() - S(h, 12) - bw - dw - ImGui::GetStyle().ItemSpacing.x;
    ImGui::SameLine(std::max(right, ImGui::GetCursorPosX()));
    ImGui::SetCursorPosY(y);
    if (btn(h, details, kWhite)) g_detail = e.id;
    ImGui::SameLine();
    ImGui::SetCursorPosY(y);
    if (btn(h, a.label.c_str(), a.color, a.enabled)) run_action(a, e);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImGui::PopID();
}

void details(const Host& h, const Entry& e) {
    if (btn(h, tr("launcher.store.back"), kWhite) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) {
        g_detail.clear();
        return;
    }
    ImGui::Dummy(ImVec2(0, S(h, 6)));
    picture(h, e, S(h, 128));
    ImGui::SameLine(0, S(h, 18));
    ImGui::BeginGroup();
    if (h.title) ImGui::PushFont(h.title);
    ImGui::SetWindowFontScale(0.85f);
    ImGui::TextWrapped("%s", e.name.c_str());
    ImGui::SetWindowFontScale(1.0f);
    if (h.title) ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_Text, col4(kInkSoft));
    ImGui::TextUnformatted((trf("launcher.store.by", e.author_name) + "  (@" + e.author_login + ")").c_str());
    ImGui::PopStyleColor();
    chip(h, kind_label(e.kind), (kind_color(e.kind) & 0x00FFFFFF) | 0x50000000, kInk);
    for (const std::string& t : e.tags) {
        ImGui::SameLine(0, S(h, 6));
        chip(h, t.c_str(), kSandDeep, kInk);
    }
    stats(h, e);
    ImGui::EndGroup();
    ImGui::Dummy(ImVec2(0, S(h, 6)));
    const Action a = action_for(e);
    if (btn(h, a.label.c_str(), a.color, a.enabled)) run_action(a, e);
    ImGui::SameLine();
    if (!e.issue_url.empty() && btn(h, tr("launcher.store.like"), kBlue)) SDL_OpenURL(e.issue_url.c_str());
    if (!e.homepage.empty()) {
        ImGui::SameLine();
        if (btn(h, tr("launcher.store.homepage"), kWhite)) SDL_OpenURL(e.homepage.c_str());
    }
    ImGui::PushStyleColor(ImGuiCol_Text, col4(kInkSoft));
    ImGui::SetWindowFontScale(0.84f);
    if (!a.why.empty()) ImGui::TextWrapped("%s", a.why.c_str());
    ImGui::TextWrapped("%s", tr("launcher.store.like_hint"));
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, S(h, 4)));
    ImGui::Separator();
    ImGui::TextWrapped("%s", e.description.c_str());
    ImGui::Dummy(ImVec2(0, S(h, 4)));
    if (ImGui::BeginTable("facts", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("key", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        auto row = [](const char* k, const std::string& v) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", k);
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", v.c_str());
        };
        auto inst = g_installed.find(e.id);
        row(tr("launcher.store.version"), e.version + (inst != g_installed.end() ? "  (" + trf("launcher.store.have", inst->second.version) + ")" : ""));
        row(tr("launcher.store.updated_at"), day(e.updated_at));
        row(tr("launcher.store.license"), e.license);
        row(tr("launcher.store.requires"), "Project Dodo " + e.min_dodo_version + "+, " + tr("launcher.store.game") + " " + e.game_version);
        row(tr("launcher.store.downloads"), std::to_string(e.downloads));
        row(tr("launcher.store.likes"), std::to_string(e.likes));
        std::string files;
        for (const File& f : e.files) files += (files.empty() ? "" : "\n") + f.path;
        row(tr("launcher.store.files"), files.empty() ? "-" : files);
        ImGui::EndTable();
    }
    if (!e.changelog.empty()) {
        ImGui::Dummy(ImVec2(0, S(h, 4)));
        ImGui::TextDisabled("%s", tr("launcher.store.changelog"));
        ImGui::TextWrapped("%s", e.changelog.c_str());
    }
}

}  // namespace

bool enabled() { return settings().get("launcher.store", "1") != "0"; }

std::string index_url() {
    std::string u = settings().get("launcher.store_index_url", "");
    return u.empty() ? kDefaultIndexUrl : u;
}

void open() {
    if (!enabled()) return;
    g_open_requested = true;
}

bool is_open() { return g_open || g_open_requested; }

bool busy() {
    if (!is_open()) return false;
    if (ImGui::GetTime() - g_opened_at < 0.3) return true;
    Shared& sh = shared();
    std::lock_guard lk(sh.lock);
    return sh.fetching || sh.thumbs_running || !sh.thumbs_ready.empty() || sh.fetched ||
           (sh.install.stage != Stage::Idle);
}

void draw(const Host& h) {
    if (g_open_requested) {
        g_open_requested = false, g_open = true, g_opened_at = ImGui::GetTime();
        g_detail.clear(), g_notice.clear();
        if (!g_have_index || g_url != index_url()) g_have_index = false, g_index = {}, load_cache();
        refresh_installed(h.data_root);
        start_fetch();
        ImGui::OpenPopup("mod_store");
    }
    if (!g_open) return;
    if (g_installed_root != h.data_root) refresh_installed(h.data_root);
    // What the threads left.
    {
        Shared& sh = shared();
        std::unique_lock lk(sh.lock);
        if (sh.fetched) {
            sh.fetched = false;
            if (sh.fetch_ok) {
                g_index = std::move(sh.fetched_index), g_have_index = true, g_offline = false, g_url = index_url();
                g_cache_date = g_index.generated_at;
            } else {
                g_offline = true;
            }
        }
    }
    if (g_have_index) start_thumbs();
    make_textures(h);
    finish_install(h);

    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize(ImVec2(std::min(ds.x * 0.96f, S(h, 1180)), std::min(ds.y * 0.94f, S(h, 720))));
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("mod_store", nullptr,
                                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        g_open = false;
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // The title: a lagoon circle with a little shop awning, and the name.
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float r = S(h, 18);
        dl->AddCircleFilled(ImVec2(p.x + r, p.y + r), r, kMint);
        const float aw = r * 1.1f, ax = p.x + r - aw * 0.5f, ay = p.y + r * 0.55f;
        for (int k = 0; k < 4; k++)
            dl->AddRectFilled(ImVec2(ax + aw * k / 4, ay), ImVec2(ax + aw * (k + 1) / 4, ay + r * 0.38f),
                              k % 2 ? kWhite : kRed, 0);
        dl->AddRectFilled(ImVec2(ax + aw * 0.12f, ay + r * 0.38f), ImVec2(ax + aw * 0.88f, ay + r * 0.95f), kWhite);
        dl->AddRectFilled(ImVec2(ax + aw * 0.4f, ay + r * 0.58f), ImVec2(ax + aw * 0.6f, ay + r * 0.95f), kLeafDeep);
        ImFont* f = h.title ? h.title : ImGui::GetFont();
        const float fs = f->FontSize * ImGui::GetIO().FontGlobalScale * 0.8f;
        dl->AddText(f, fs, ImVec2(p.x + 2 * r + S(h, 12), p.y + r - fs * 0.6f), kInk, tr("launcher.store.title"));
        ImGui::Dummy(ImVec2(0, 2 * r + S(h, 6)));
    }
    ImGui::PushStyleColor(ImGuiCol_Text, col4(kInkSoft));
    ImGui::TextWrapped("%s", tr("launcher.store.hint"));
    ImGui::PopStyleColor();

    // Status: loading, offline, or how many mods and from when.
    Shared& sh = shared();
    bool fetching;
    {
        std::lock_guard lk(sh.lock);
        fetching = sh.fetching;
    }
    std::string status;
    unsigned status_col = kInkSoft;
    if (!g_have_index && fetching) status = tr("launcher.store.loading");
    else if (!g_have_index) status = tr("launcher.store.offline_empty"), status_col = kRed;
    else if (g_offline) status = trf("launcher.store.offline", day(g_cache_date)), status_col = kOrange;
    else status = translate("launcher.store.count", {std::to_string(g_index.mods.size()), day(g_cache_date)},
                            "{} mods, list from {}");
    if (!g_notice.empty()) status = g_notice, status_col = g_notice_ok ? kLeafDeep : kRed;
    ImGui::PushStyleColor(ImGuiCol_Text, col4(status_col));
    ImGui::TextWrapped("%s", status.c_str());
    ImGui::PopStyleColor();

    const float footer = S(h, 16) + ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().ItemSpacing.y;
    const Entry* shown = nullptr;
    for (const Entry& e : g_index.mods)
        if (e.id == g_detail) shown = &e;
    if (!shown) g_detail.clear();

    if (!shown) {
        // Search and sort.
        const char* sorts[] = {tr("launcher.store.sort.likes"), tr("launcher.store.sort.downloads"), tr("launcher.store.sort.new")};
        float combo_w = 0;
        for (const char* s : sorts) combo_w = std::max(combo_w, ImGui::CalcTextSize(s).x);
        combo_w += S(h, 56);
        ImGui::SetNextItemWidth(std::max(S(h, 160), ImGui::GetContentRegionAvail().x - combo_w - ImGui::GetStyle().ItemSpacing.x));
        ImGui::InputTextWithHint("##search", tr("launcher.store.search"), g_search, sizeof g_search);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(combo_w);
        ImGui::Combo("##sort", &g_sort, sorts, 3);
    }
    ImGui::Dummy(ImVec2(0, S(h, 4)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(h, 12), S(h, 12)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, S(h, 16));
    ImGui::BeginChild("##store_body", ImVec2(0, std::max(S(h, 140), ImGui::GetContentRegionAvail().y - footer)),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar(2);
    if (shown) {
        details(h, *shown);
    } else {
        std::vector<const Entry*> list;
        for (const Entry& e : g_index.mods)
            if (matches(e, g_search)) list.push_back(&e);
        std::stable_sort(list.begin(), list.end(), [](const Entry* a, const Entry* b) {
            if (g_sort == 1) return a->downloads > b->downloads;
            if (g_sort == 2) return a->updated_at > b->updated_at;
            return a->likes != b->likes ? a->likes > b->likes : a->downloads > b->downloads;
        });
        if (list.empty() && g_have_index)
            ImGui::TextDisabled("%s", tr(g_index.mods.empty() ? "launcher.store.empty" : "launcher.store.none"));
        const float avail = ImGui::GetContentRegionAvail().x, gap = S(h, 12);
        const int cols = avail >= S(h, 760) ? 2 : 1;
        const float w = (avail - gap * float(cols - 1)) / float(cols);
        const float height = S(h, 96) + ImGui::GetTextLineHeightWithSpacing() * 2 + ImGui::GetFrameHeight();
        for (size_t i = 0; i < list.size(); i++) {
            if (i % size_t(cols)) ImGui::SameLine(0, gap);
            card(h, *list[i], w, height);
            if (i % size_t(cols) == size_t(cols - 1)) ImGui::Dummy(ImVec2(0, gap - ImGui::GetStyle().ItemSpacing.y));
        }
    }
    ImGui::EndChild();

    ImGui::Dummy(ImVec2(0, S(h, 4)));
    if (btn(h, tr("launcher.store.refresh"), kBlue, !fetching)) start_fetch();
    ImGui::SameLine();
    if (btn(h, tr("launcher.store.publish"), kWhite)) SDL_OpenURL((std::string(kStorePage) + "/blob/main/CONTRIBUTING.md").c_str());
    const char* close_l = tr("launcher.addons.close");
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - button_w(h, close_l)));
    const bool typing = ImGui::GetIO().WantTextInput;
    if (btn(h, close_l, kWhite) ||
        (!typing && !shown && (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)))) {
        g_open = false;
        ImGui::CloseCurrentPopup();
    } else if (shown && (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false))) {
        g_detail.clear();
    }
    ImGui::EndPopup();
}

}  // namespace launcher::store
