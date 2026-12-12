// The button icon archives (runtime/src/glyph_font.cpp) from the game's own font archive:
//   glyph_font_test <romfs> [<out>]   (the RomFS with the update applied, e.g. <data root>/extract/romfs)
// Every style and layout the runtime asks for builds; only ParkExt changes. With <out>, the archives are written as
// <out>/glyphs_<style>/<layout>/romfs/Font/ScalableFont.sarc.zs, where tools/make_button_glyphs.py writes its own.
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "glyph_font.h"
#include "nookkit.h"

namespace nx {
void log(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    va_end(a);
    std::printf("\n");
}
// nookkit.cpp's install glue, unused here.
std::string read_game_file(const std::string&) { return {}; }
void add_virtual_file(const std::string&, std::string) {}
std::vector<std::string> romfs_mod_roots() { return {}; }
}  // namespace nx

using namespace nx;

static int failures = 0;
#define CHECK(c)                                                                        \
    do {                                                                                \
        if (!(c)) std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c), failures++; \
    } while (0)

static std::string read_file(const std::filesystem::path& p) {
    std::string s;
    if (FILE* f = std::fopen(p.string().c_str(), "rb")) {
        char buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
        std::fclose(f);
    }
    return s;
}

static uint32_t be32(const std::string& d, size_t o) {
    return uint32_t(uint8_t(d[o])) << 24 | uint32_t(uint8_t(d[o + 1])) << 16 | uint32_t(uint8_t(d[o + 2])) << 8 |
           uint8_t(d[o + 3]);
}

// A TTF's tables by tag, each as (offset, bytes).
static std::map<std::string, std::pair<uint32_t, std::string>> tables(const std::string& ttf) {
    std::map<std::string, std::pair<uint32_t, std::string>> t;
    if (ttf.size() < 12) return t;
    size_t n = size_t(uint8_t(ttf[4])) << 8 | uint8_t(ttf[5]);
    for (size_t k = 0; k < n && 12 + 16 * k + 16 <= ttf.size(); k++) {
        size_t r = 12 + 16 * k;
        uint32_t off = be32(ttf, r + 8), len = be32(ttf, r + 12);
        if (off <= ttf.size() && len <= ttf.size() - off) t[ttf.substr(r, 4)] = {off, ttf.substr(off, len)};
    }
    return t;
}

static KeyNames keys_of(std::initializer_list<const char*> shown) {
    KeyNames k;
    size_t i = 0;
    for (const char* s : shown) k[i++] = {s, "Q"};
    return k;
}
// platform_sdl.cpp's defaults, in kKeyNames order.
static const KeyNames kDefaultKeys = keys_of({"W", "S", "A", "D", "I", "K", "J", "L", "Space", "Left Shift", "X", "F",
                                              "Q", "E", "Z", "C", "Return", "Escape", "Up", "Down", "Left", "Right"});
// Long names, a keypad key and letters the label font may not have (each falls back to its US name, "Q").
static const KeyNames kLongKeys = keys_of({"Up", "Down", "Left", "Right", "Keypad 8", "Keypad 2", "Keypad 4",
                                           "Keypad 6", "Right Shift", "Backspace", "Ж", "日本", "Left Ctrl",
                                           "Right Alt", "PageUp", "PageDown", "CapsLock", "Delete", "W", "S", "A",
                                           "D"});

// Every icon font shares the layout: same size, every table but glyf and hmtx byte for byte, glyf last. The base font
// shares the directory, glyf's declared length included, and only differs in glyf, hmtx and loca, its glyphs at their own
// size: it is no bigger than the game's own ParkExt.
static void check_layout(const std::string& archive, const char* out) {
    std::string error;
    CHECK(!icon_layout("not an archive", &error) && !error.empty());
    error.clear();
    auto layout = icon_layout(archive, &error);
    CHECK(layout && error.empty());
    if (!layout) return;
    const std::string first = icon_font(*layout, "switch", "console", nullptr, &error);
    CHECK(!first.empty() && error.empty());
    const auto want = tables(first);
    const size_t dir = first.size() >= 12 ? 12 + 16 * (size_t(uint8_t(first[4])) << 8 | uint8_t(first[5])) : 0;
    CHECK(want.count("glyf") && want.count("hmtx") && want.count("loca"));
    std::vector<std::pair<std::string, std::string>> fonts;
    for (const char* style : {"switch", "xbox", "playstation", "playstation5"})
        for (const char* l : {"console", "xbox"})
            fonts.push_back({std::string(style) + "/" + l, icon_font(*layout, style, l, nullptr, &error)});
    fonts.push_back({"keyboard/default", icon_font(*layout, "keyboard", "console", &kDefaultKeys, &error)});
    fonts.push_back({"keyboard/long", icon_font(*layout, "keyboard", "console", &kLongKeys, &error)});
    CHECK(error.empty());
    if (!error.empty()) std::printf("icon_font: %s\n", error.c_str());
    CHECK(icon_font(*layout, "keyboard", "console", nullptr, &error).empty());  // keyboard needs its keys
    for (auto& [name, ttf] : fonts) {
        std::printf("%s: %zu bytes\n", name.c_str(), ttf.size());
        CHECK(ttf.size() == first.size());
        CHECK(ttf.compare(0, dir, first, 0, dir) == 0);  // the table directory, checksums included
        const auto got = tables(ttf);
        CHECK(got.count("glyf") && got.at("glyf").first + got.at("glyf").second.size() == ttf.size());  // glyf last
        CHECK(got.size() == want.size());
        for (auto& [tag, t] : want) {
            auto it = got.find(tag);
            CHECK(it != got.end() && it->second.first == t.first && it->second.second.size() == t.second.size());
            if (it != got.end() && tag != "glyf" && tag != "hmtx" && it->second.second != t.second)
                std::printf("FAIL %s: table %s differs\n", name.c_str(), tag.c_str()), failures++;
        }
    }
    CHECK(fonts[6].second != fonts[7].second);  // the keys show
    CHECK(fonts[1].second != first);            // the layout moves A and B

    error.clear();
    const std::string base = icon_base(*layout, &error);
    std::printf("base: %zu bytes\n", base.size());
    CHECK(!base.empty() && error.empty());
    if (!error.empty()) std::printf("icon_base: %s\n", error.c_str());
    CHECK(base.size() >= dir && base.compare(0, dir, first, 0, dir) == 0);
    const auto got = tables(base);  // glyf is left out: its declared length goes past the base's end
    CHECK(!got.count("glyf") && got.size() + 1 == want.size());
    for (auto& [tag, t] : got) {
        CHECK(want.count(tag) && want.at(tag).first == t.first && want.at(tag).second.size() == t.second.size());
        if (want.count(tag) && tag != "hmtx" && tag != "loca" && want.at(tag).second != t.second)
            std::printf("FAIL base: table %s differs\n", tag.c_str()), failures++;
    }
    const std::string served = icon_archive(*layout, base);
    const auto names = nookkit::archive_files(archive);
    CHECK(nookkit::archive_files(served) == names);
    for (const std::string& n : names) {
        const std::string a = nookkit::archive_file(archive, n), b = nookkit::archive_file(served, n);
        CHECK(n == "ParkExt.bfttf" ? b.size() <= a.size() && b != a : b == a);
    }
    if (out) {
        namespace fs = std::filesystem;
        fs::path dir = fs::path(out) / "icon_fonts";
        fs::create_directories(dir);
        for (auto& [name, ttf] : fonts) {
            std::string file = name;
            for (char& c : file) c = c == '/' ? '_' : c;
            if (FILE* f = std::fopen((dir / (file + ".ttf")).string().c_str(), "wb")) {
                std::fwrite(ttf.data(), 1, ttf.size(), f);
                std::fclose(f);
            }
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: glyph_font_test <romfs> [<out>]\n");
        return 64;
    }
    namespace fs = std::filesystem;
    const std::string archive = read_file(fs::path(argv[1]) / "Font" / "ScalableFont.sarc.zs");
    CHECK(!archive.empty());
    check_layout(archive, argc > 2 ? argv[2] : nullptr);
    std::printf(failures ? "%d failures\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
