// The button icon archives (runtime/src/glyph_font.cpp) from the game's own font archive:
//   glyph_font_test <romfs> [<out>]   (the RomFS with the update applied, e.g. <data root>/extract/romfs)
// Every style and layout the runtime asks for builds; only ParkExt changes. With <out>, the archives are written as
// <out>/glyphs_<style>/<layout>/romfs/Font/ScalableFont.sarc.zs, where tools/make_button_glyphs.py writes its own.
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <string>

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

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: glyph_font_test <romfs> [<out>]\n");
        return 64;
    }
    namespace fs = std::filesystem;
    const std::string archive = read_file(fs::path(argv[1]) / "Font" / "ScalableFont.sarc.zs");
    CHECK(!archive.empty());
    const auto names = nookkit::archive_files(archive);
    std::string error;
    CHECK(button_glyph_archive("not an archive", "xbox", "console", &error).empty() && !error.empty());
    for (const char* style : {"xbox", "playstation", "switch"})
        for (const char* layout : {"console", "xbox"}) {
            if (std::string(style) == "switch" && std::string(layout) == "console") continue;  // the RomFS's own
            error.clear();
            const std::string out = button_glyph_archive(archive, style, layout, &error);
            std::printf("%s/%s: %zu bytes%s%s\n", style, layout, out.size(), error.empty() ? "" : ", ", error.c_str());
            CHECK(!out.empty());
            CHECK(nookkit::archive_files(out) == names);
            for (const std::string& n : names)
                CHECK((nookkit::archive_file(out, n) == nookkit::archive_file(archive, n)) == (n != "ParkExt.bfttf"));
            if (argc > 2 && !out.empty()) {
                fs::path dir = fs::path(argv[2]) / (std::string("glyphs_") + style) / layout / "romfs" / "Font";
                fs::create_directories(dir);
                FILE* f = std::fopen((dir / "ScalableFont.sarc.zs").string().c_str(), "wb");
                CHECK(f && std::fwrite(out.data(), 1, out.size(), f) == out.size());
                if (f) std::fclose(f);
            }
        }
    std::printf(failures ? "%d failures\n" : "ok\n", failures);
    return failures ? 1 : 0;
}
