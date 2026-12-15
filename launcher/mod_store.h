// The Mod Store (launcher/mod_store.cpp, the page: launcher/page_store.cpp): mods without game files that the
// community publishes on GitHub (Nycolazs/ProjectDodo-Mods), listed by an index.json on GitHub Pages.
//
// The store's index names each mod's zip (a GitHub Release asset) with its size and SHA-256, and the files in it with
// theirs. An entry the launcher can't trust is left out of the list: a zip from anywhere but GitHub Releases (or, for
// a test index on disk, a file:// path), a file path with "..", a game file's or a program's extension, a size over
// the store's limits. A downloaded zip is installed only when its size and SHA-256 are the index's, and every file in
// it is one the index lists, with that SHA-256; then mod_manager imports it like a zip from the Mods page.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

struct ImFont;
struct SDL_Window;

namespace launcher::store {

constexpr const char* kDefaultIndexUrl = "https://nycolazs.github.io/ProjectDodo-Mods/index.json";
constexpr const char* kStorePage = "https://github.com/Nycolazs/ProjectDodo-Mods";
constexpr uint64_t kMaxIndexBytes = 8u << 20;
constexpr uint64_t kMaxZipBytes = 16u << 20;
constexpr uint64_t kMaxThumbBytes = 1u << 20;
constexpr size_t kMaxFiles = 200;

// ---- the index (pure: tests/mod_store_test.cpp) ------------------------------------------------------------------

struct File {
    std::string path, sha256;
};

struct Entry {
    std::string id, name, author_login, author_name, version, description, kind, game_version, min_dodo_version,
        license, homepage, external_url, changelog;
    std::vector<std::string> tags;
    std::vector<File> files;
    int64_t downloads = 0, likes = 0, comments = 0;
    std::string issue_url, release_url, zip_url, zip_sha256, thumbnail_url, updated_at, created_at;
    uint64_t zip_size = 0;
    // What mod_manager imports: NookKit patches, and Luau script mods (imported off: the Mods window asks first).
    bool installable() const { return kind == "nookkit" || kind == "luau"; }
};

struct Index {
    int format = 0;
    std::string generated_at;
    std::vector<Entry> mods;
    std::vector<std::string> refused;  // "<id>: why", for the log
};

// The index's text: false (and *error) when it isn't an index this launcher reads. Entries that break a rule are left
// out and named in `refused`; `index_url` decides which zip and picture addresses are allowed (entry_problem).
bool parse_index(const std::string& json, const std::string& index_url, Index& out, std::string* error = nullptr);

// Why the launcher refuses an entry ("" when it doesn't): ids, versions, hashes and sizes of the right form, zip and
// thumbnail addresses it may fetch, and only paths and extensions a store mod may have.
std::string entry_problem(const Entry& e, const std::string& index_url);

// A path inside a mod (from the index or a zip): relative, '/' separated, no "..", no drive or root, plain names.
bool safe_relative_path(const std::string& path);
// A game file's, a program's or an archive's extension (".sarc", ".zs", ".nso", ".exe", ".zip"...): never installed.
bool forbidden_extension(const std::string& path);

// MAJOR.MINOR.PATCH (an optional "v", and anything after a '-' ignored: "v1.1.0-3-gabc"); false when not a version.
bool parse_version(const std::string& text, int out[3]);
int compare_versions(const std::string& a, const std::string& b);  // <0, 0, >0; an unreadable version is the lowest

// SHA-256 of a file, lowercase hex ("" when it can't be read).
std::string file_sha256(const std::string& path);
// The downloaded zip against its entry: its size, its SHA-256, and every file in it (a stored zip: what the store
// publishes) under "<id>/", listed by the entry with the same SHA-256, besides <id>/mod.json. "" when it matches.
std::string verify_zip(const std::string& zip_path, const Entry& e);

// What the launcher writes in an installed mod's folder (mods/<local id>/.dodo-store), and reads back.
struct Installed {
    std::string local_id, store_id, version, sha256;
};
std::string marker_text(const Entry& e);
bool parse_marker(const std::string& text, Installed& out);
// Every mod of the game folder installed from the store, by store id.
std::map<std::string, Installed> installed_mods(const std::string& data_root);
constexpr const char* kMarkerName = ".dodo-store";

// ---- the page (page_store.cpp) -----------------------------------------------------------------------------------

// What the page needs from the launcher's other pages, so it stays a page of its own.
struct Host {
    SDL_Window* window = nullptr;
    std::string data_root;   // the game folder's data root: mods/ and config.ini
    float scale = 1;         // design pixels to screen pixels
    ImFont* title = nullptr;
    bool (*button)(const char* label, unsigned color, bool enabled, float width) = nullptr;
    void (*toast)(const std::string& text) = nullptr;
    void (*mods_changed)() = nullptr;  // config.ini and the Mods page's list, read again
};

bool enabled();             // launcher.store = 1 (the default)
std::string index_url();    // launcher.store_index_url, else kDefaultIndexUrl
void open();                // shows the store (its list fetched in the background, the cached one shown meanwhile)
bool is_open();
bool busy();                // something downloads or animates: draw at full rate
// Draws the store as a modal over the current window, when open; call every frame inside the Mods window.
void draw(const Host& host);

}  // namespace launcher::store
