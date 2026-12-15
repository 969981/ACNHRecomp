// Project Dodo's shared look (theme.h): style, fonts, icons and the screen's parts.
#include "ui/theme.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// stb_truetype, the rasterizer Dear ImGui already uses. A second static copy so a system font can be rejected
// before it is merged: a face ImGui cannot parse fails the whole atlas.
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"

#if __has_include(<nx/runtime.h>) && !defined(NX_LAUNCHER_UI)
#include <nx/runtime.h>
#define THEME_LOG(...) nx::log(__VA_ARGS__)
#else  // the launcher: no runtime, stderr
#include <cstdio>
#define THEME_LOG(fmt, ...) std::fprintf(stderr, fmt "\n", __VA_ARGS__)
#endif

#include "ui/i18n.h"
#include "imgui_internal.h"  // the last item's flags and focus (theme_button, theme_nav_focused)
#include "ui/IconsLucide.h"  // IconFontCppHeaders: the codepoints of assets/fonts/Lucide-launcher.ttf

namespace nx::ui {

// Subset of Noto Sans (SIL OFL 1.1): the menu's CJK glyphs when the system face is missing or unreadable.
extern const unsigned char kUiCjkTtf[];
extern const int kUiCjkTtfSize;
extern const unsigned char kUiHangulTtf[];
extern const int kUiHangulTtfSize;

namespace {

// A rounded sans font from the system for the menus, plus a CJK one when the menu language needs it. Searched in
// the usual places of each OS; ImGui's built-in font when none is found.
std::string find_font(bool cjk, const std::string& user_font) {
    namespace fs = std::filesystem;
    std::vector<std::string> c;
    if (cjk) {
        c = {"/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc", "/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc",
             "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Bold.ttc",
             "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/System/Library/Fonts/PingFang.ttc",
             "/System/Library/Fonts/Hiragino Sans GB.ttc", "C:\\Windows\\Fonts\\msyhbd.ttc",
             "C:\\Windows\\Fonts\\YuGothB.ttc", "C:\\Windows\\Fonts\\malgunbd.ttf",
             "/system/fonts/NotoSansCJK-Regular.ttc"};
    } else {
        if (!user_font.empty()) c.push_back(user_font);  // a font of the player's choice
        for (const char* p :
             {"/usr/share/fonts/truetype/nunito/Nunito-Bold.ttf", "/usr/share/fonts/truetype/quicksand/Quicksand-Bold.ttf",
              "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf",
              "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
              "/usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf", "/System/Library/Fonts/Supplemental/Arial Rounded Bold.ttf",
              "/System/Library/Fonts/Helvetica.ttc", "C:\\Windows\\Fonts\\segoeuib.ttf", "C:\\Windows\\Fonts\\arialbd.ttf",
              "/system/fonts/RobotoStatic-Regular.ttf", "/system/fonts/Roboto-Regular.ttf"})
            c.push_back(p);
    }
    std::error_code ec;
    for (const auto& p : c)
        if (fs::is_regular_file(fs::u8path(p), ec)) return p;
    return "";
}

// True when stb can draw `cp` from face 0. CFF2 variable fonts (some Android Noto Sans builds) fail this and must
// not be merged: one unreadable face fails the whole atlas, and the menu then falls back to "?" again.
bool file_draws(const std::string& path, int cp) {
    namespace fs = std::filesystem;
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff n = in.tellg();
    if (n <= 0 || n > 40 * 1024 * 1024) return false;
    in.seekg(0);
    std::vector<unsigned char> data(static_cast<size_t>(n));
    if (!in.read(reinterpret_cast<char*>(data.data()), n)) return false;
    const int off = stbtt_GetFontOffsetForIndex(data.data(), 0);
    if (off < 0) return false;
    stbtt_fontinfo info;
    return stbtt_InitFont(&info, data.data(), off) && stbtt_FindGlyphIndex(&info, cp) != 0;
}

// A font with Cyrillic and the rest of the extended ranges, merged under the menu font: rounded fonts such as
// Quicksand have no Cyrillic, which then showed as "?" in Russian. Glyphs the menu font has keep its look.
std::string find_cover_font(const std::string& latin) {
    namespace fs = std::filesystem;
    std::error_code ec;
    for (const char* p :
         {"/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf",
          "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
          "/usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf", "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
          "C:\\Windows\\Fonts\\segoeuib.ttf", "C:\\Windows\\Fonts\\arialbd.ttf",
          "/system/fonts/NotoSans-Regular.ttf", "/system/fonts/NotoSans-VF.ttf",
          "/system/fonts/RobotoStatic-Regular.ttf", "/system/fonts/Roboto-Regular.ttf"})
        if (latin != p && fs::is_regular_file(fs::u8path(p), ec) && file_draws(p, 0x0416)) return p;  // Ж
    return "";
}

// Dear ImGui 1.91 draws with stb_truetype, which reads TrueType and CFF but not CFF2. Android 15+ replaced
// /system/fonts/NotoSansCJK-Regular.ttc with a CFF2 variable collection, so merging it failed the atlas and the
// menu kept only a Latin font. Every missing glyph is then "?".
int preferred_cjk_face(const std::string& lang) {
    if (lang == "zh-CN") return 2;  // Noto CJK collection: JP, KR, SC, TC, HK
    if (lang == "zh-TW") return 3;
    if (lang == "ko") return 1;
    return 0;
}

int cjk_face_index(const unsigned char* data, int faces, int prefer) {
    auto draws_han = [&](int i) {
        if (i < 0 || i >= faces) return false;
        const int off = stbtt_GetFontOffsetForIndex(data, i);
        if (off < 0) return false;
        stbtt_fontinfo info;
        if (!stbtt_InitFont(&info, data, off)) return false;
        return stbtt_FindGlyphIndex(&info, 0x4E2D) != 0;  // 中
    };
    if (draws_han(prefer)) return prefer;
    for (int i = 0; i < faces; i++)
        if (draws_han(i)) return i;
    return -1;
}

bool usable_cjk_file(const std::string& path, int prefer, int* index) {
    namespace fs = std::filesystem;
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff n = in.tellg();
    if (n <= 0 || n > 80 * 1024 * 1024) return false;
    in.seekg(0);
    std::vector<unsigned char> data(static_cast<size_t>(n));
    if (!in.read(reinterpret_cast<char*>(data.data()), n)) return false;
    int faces = stbtt_GetNumberOfFonts(data.data());
    if (faces <= 0) faces = 1;
    const int face = cjk_face_index(data.data(), faces, prefer);
    if (face < 0) return false;
    *index = face;
    return true;
}

#if defined(__ANDROID__)
bool name_looks_cjk(std::string name) {
    for (char& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
    for (const char* k : {"cjk", "fallback", "misans", "harmony", "sourcehan", "notosanssc", "notosanstc", "notoserif",
                          "droidsans", "hans", "hant", "chinese"})
        if (name.find(k) != std::string::npos) return true;
    return false;
}
#endif

// The first face stb can draw 中 from. `index` is its number inside a collection.
std::string find_cjk_font(const std::string& lang, const std::string& user_font, int* index) {
    namespace fs = std::filesystem;
    const int prefer = preferred_cjk_face(lang);
    std::vector<std::string> c;
    if (!user_font.empty()) c.push_back(user_font);
    for (const char* p : {"/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc",
                          "/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc",
                          "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Bold.ttc",
                          "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
                          "/System/Library/Fonts/PingFang.ttc", "/System/Library/Fonts/Hiragino Sans GB.ttc",
                          "C:\\Windows\\Fonts\\msyhbd.ttc", "C:\\Windows\\Fonts\\YuGothB.ttc",
                          "C:\\Windows\\Fonts\\malgunbd.ttf", "/system/fonts/NotoSansCJK-Regular.ttc",
                          "/system/fonts/NotoSansCJK-Regular.otf", "/product/fonts/NotoSansCJK-Regular.ttc",
                          "/system/fonts/NotoSansSC-Regular.otf", "/system/fonts/NotoSansHans-Regular.otf",
                          "/system/fonts/DroidSansFallbackFull.ttf", "/system/fonts/DroidSansFallback.ttf",
                          "/system/fonts/NotoSerifCJK-Regular.ttc", "/product/fonts/NotoSerifCJK-Regular.ttc"})
        c.push_back(p);
    std::error_code ec;
#if defined(__ANDROID__)
    for (const char* dir : {"/system/fonts", "/product/fonts", "/system_ext/fonts"}) {
        fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
        for (int n = 0; !ec && it != end && n < 400; it.increment(ec), n++) {
            if (!it->is_regular_file(ec)) continue;
            const std::string name = it->path().filename().string();
            if (!name_looks_cjk(name)) continue;
            c.push_back(it->path().string());
        }
        ec.clear();
    }
#endif
    for (const std::string& p : c) {
        if (!fs::is_regular_file(fs::u8path(p), ec)) continue;
        if (usable_cjk_file(p, prefer, index)) return p;
    }
    return "";
}

struct Embedded {
    const void* data = nullptr;
    int size = 0;
};
Embedded g_embedded_body, g_embedded_title, g_embedded_icons;
ImFont* g_icon_font = nullptr;  // the last theme_build_fonts' ThemeFonts::icons (theme_icon)

}  // namespace

void theme_set_embedded_fonts(const void* body, int body_size, const void* title, int title_size) {
    g_embedded_body = {body, body_size};
    g_embedded_title = {title, title_size};
}

void theme_set_embedded_icons(const void* data, int size) { g_embedded_icons = {data, size}; }

float theme_scale(float width, float height) {
    if (height > width) return std::clamp(width / 720.0f, 0.6f, 4.0f);
    return std::clamp(std::min(width / 1280.0f, height / 720.0f), 0.6f, 4.0f);
}

ImU32 theme_rgb(int r, int g, int b, int a) { return IM_COL32(r, g, b, a); }

ThemeFonts theme_build_fonts(float scale, const std::string& user_font) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    const std::string& lang = ui_language();
    bool cjk = lang == "ja" || lang == "ko" || lang == "zh-CN" || lang == "zh-TW";
    // The CJK font is merged in every language: in full for ja/ko/zh, else only for the languages' own names in the
    // language lists (日本語, 한국어, 中文).
    int cjk_index = 0;
    std::string latin = find_font(false, user_font), cover = find_cover_font(latin);
    std::string extra = find_cjk_font(lang, user_font, &cjk_index);
    bool embed = extra.empty();  // no system face stb can draw; the Noto subset compiled into the app
    static ImVector<ImWchar> ranges;  // Latin + Latin-1/Extended + Cyrillic + Vietnamese + general punctuation + arrows/dashes
    ranges.clear();
    ImFontGlyphRangesBuilder rb;
    rb.AddRanges(io.Fonts->GetGlyphRangesDefault());
    rb.AddRanges(io.Fonts->GetGlyphRangesCyrillic());
    rb.AddRanges(io.Fonts->GetGlyphRangesVietnamese());
    static const ImWchar more[] = {0x0100, 0x024F, 0x2000, 0x206F, 0x2190, 0x21FF, 0x2212, 0x2212, 0x25A0, 0x25FF, 0};
    rb.AddRanges(more);
    rb.BuildRanges(&ranges);
    static ImVector<ImWchar> cjk_ranges;
    cjk_ranges.clear();
    ImFontGlyphRangesBuilder cb;
    if (cjk) {
        // ChineseFull is every ideograph and GetGlyphRangesKorean is every Hangul syllable. Either one, from a
        // complete system face, makes an atlas a phone will not build. The failure path then kept only the Latin
        // font, so Korean (and a traditional menu) became "?" even after simplified Chinese worked. The menu's own
        // characters are added from its strings below; simplified common and the Japanese list stay, they are the
        // size that already fits.
#if defined(__ANDROID__)
        if (lang == "ja") cb.AddRanges(io.Fonts->GetGlyphRangesJapanese());
        else if (lang != "ko") cb.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
#else
        cb.AddRanges(lang == "ja" ? io.Fonts->GetGlyphRangesJapanese()
                     : lang == "ko" ? io.Fonts->GetGlyphRangesKorean()
                     : lang == "zh-TW" ? io.Fonts->GetGlyphRangesChineseFull()
                                       : io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
#endif
        struct Visit {
            static void fn(const char* s, void* p) { static_cast<ImFontGlyphRangesBuilder*>(p)->AddText(s); }
        };
        ui_visit_texts(lang.c_str(), Visit::fn, &cb);
    }
    for (const UiLanguage& l : ui_languages()) cb.AddText(l.native_name);
    cb.AddText("简体中文繁體中文日本語한국어");  // the game's language list (settings.cpp)
    cb.BuildRanges(&cjk_ranges);
    auto add = [&](float px, const Embedded& own) -> ImFont* {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        ImFont* f = nullptr;
        if (own.data) {
            cfg.FontDataOwnedByAtlas = false;  // static data: the atlas only reads it
            f = io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(own.data), own.size, px, &cfg, ranges.Data);
        } else if (!latin.empty()) {
            f = io.Fonts->AddFontFromFileTTF(latin.c_str(), px, &cfg, ranges.Data);
        }
        if (!f) {
            ImFontConfig d;
            d.SizePixels = px;
            f = io.Fonts->AddFontDefault(&d);
        }
        // Fredoka (the embedded title font) has no Cyrillic and little of Latin Extended: the embedded Nunito draws
        // those, so a Russian title or button no longer depends on the system having one of the fonts above (Bazzite
        // has none of those paths, and the launcher's titles were "???"). Merged glyphs only fill codepoints the
        // font lacks, so the atlas grows by those alone.
        if (f && own.data && g_embedded_body.data && own.data != g_embedded_body.data) {
            ImFontConfig m;
            m.MergeMode = true;
            m.OversampleH = 2;
            m.FontDataOwnedByAtlas = false;
            io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(g_embedded_body.data), g_embedded_body.size, px, &m,
                                           ranges.Data);
        }
        // Under an embedded font the system's covers what it still lacks.
        std::string under = own.data && !latin.empty() ? latin : cover;
        if (f && (own.data || !latin.empty()) && !under.empty()) {
            ImFontConfig m;
            m.MergeMode = true;
            m.OversampleH = 2;
            io.Fonts->AddFontFromFileTTF(under.c_str(), px, &m, ranges.Data);
        }
        auto merge_embedded = [&] {
            ImFontConfig m;
            m.MergeMode = true;
            m.OversampleH = 1;
            m.FontDataOwnedByAtlas = false;
            io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(kUiCjkTtf), kUiCjkTtfSize, px, &m, cjk_ranges.Data);
            if (kUiHangulTtfSize > 0) {
                ImFontConfig h;
                h.MergeMode = true;
                h.OversampleH = 1;
                h.FontDataOwnedByAtlas = false;
                io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(kUiHangulTtf), kUiHangulTtfSize, px, &h,
                                               cjk_ranges.Data);
            }
        };
        if (!extra.empty()) {
            ImFontConfig m;
            m.MergeMode = true;
            m.OversampleH = 1;
            m.FontNo = cjk_index;
            io.Fonts->AddFontFromFileTTF(extra.c_str(), px, &m, cjk_ranges.Data);
        }
        // A phone's CJK face is often simplified Chinese only (Noto Sans SC, MiSans, HarmonyOS Sans). It draws 中,
        // so it used to be the only face merged, and Hangul, kana and the traditional characters it lacks stayed
        // "?". The embedded subset fills those holes. MergeMode keeps the system glyph where both have one.
        merge_embedded();
        return f;
    };
    // The icons: their own font, so each is drawn at the size it needs.
    auto add_icons = [&]() -> ImFont* {
        if (!g_embedded_icons.data) return nullptr;
        static const ImWchar pua[] = {0xe000, 0xf8ff, 0};
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;
        cfg.OversampleH = 2;
        return io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(g_embedded_icons.data), g_embedded_icons.size,
                                              std::round(56.0f * scale), &cfg, pua);
    };
    // Fredoka has none of Vietnamese's own letters (ă, đ, ĩ, ơ, ũ, ư and all of U+1EA0..1EF9): merged from Nunito,
    // most words would mix two faces, so a Vietnamese menu has its titles in Nunito.
    const Embedded& title_face = lang == "vi" && g_embedded_body.data ? g_embedded_body : g_embedded_title;
    ThemeFonts fonts;
    fonts.body = add(std::round(20.0f * scale), g_embedded_body);
    fonts.title = add(std::round(30.0f * scale), title_face);
    fonts.icons = add_icons();
    // A font file the atlas cannot use makes the whole build fail and leaves it empty (0x0): on Android the backend then
    // made a zero-sized texture and the driver crashed. Then: the built-in font alone.
    unsigned char* px = nullptr;
    int w = 0, h = 0;
    auto built = [&] { return io.Fonts->Build() && (io.Fonts->GetTexDataAsRGBA32(&px, &w, &h), w > 0 && h > 0); };
    if (!built() && !extra.empty()) {  // the system face parsed and still would not pack: the embedded subset
        THEME_LOG("ui: the fonts did not build with %s: the embedded CJK font", extra.c_str());
        io.Fonts->Clear();
        extra.clear();
        embed = true;
        fonts.body = add(std::round(20.0f * scale), g_embedded_body);
        fonts.title = add(std::round(30.0f * scale), title_face);
        fonts.icons = add_icons();
    } else if (embed) {
        THEME_LOG("ui: no system CJK font stb can draw: the embedded Noto subset (%d bytes)", kUiCjkTtfSize);
    }
    if (!built()) {
        THEME_LOG("ui: the fonts did not build (%s, %s, %s): the built-in font instead", latin.c_str(), cover.c_str(),
            extra.c_str());
        io.Fonts->Clear();
        ImFontConfig d;
        d.SizePixels = std::round(20.0f * scale);
        fonts.body = io.Fonts->AddFontDefault(&d);
        ImFontConfig t;
        t.SizePixels = std::round(30.0f * scale);
        fonts.icons = nullptr;
        fonts.title = io.Fonts->AddFontDefault(&t);
        io.Fonts->Build();
    }
    g_icon_font = fonts.icons;
    return fonts;
}

void theme_apply_style(float scale) {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    s.WindowRounding = 28.0f;
    s.ChildRounding = 22.0f;
    s.FrameRounding = 14.0f;
    s.PopupRounding = 16.0f;
    s.GrabRounding = 14.0f;
    s.TabRounding = 14.0f;
    s.ScrollbarRounding = 12.0f;
    s.WindowPadding = ImVec2(26, 22);
    s.FramePadding = ImVec2(14, 8);
    s.ItemSpacing = ImVec2(12, 12);
    s.ItemInnerSpacing = ImVec2(10, 8);
    s.ScrollbarSize = 14.0f;
    s.GrabMinSize = 22.0f;
    s.WindowBorderSize = 0;
    s.ChildBorderSize = 0;
    s.FrameBorderSize = 1.5f;  // dropdowns, sliders and fields: paper edged in deep sand, apart from the sand
    s.PopupBorderSize = 0;
    s.ScaleAllSizes(scale);
    s.FrameRounding *= 2;  // pills (clamped to half the height)
    s.PopupRounding *= 1.4f;
    s.WindowRounding *= 30.0f / 28.0f;
    // Project Dodo's colours (theme.h): a cream page, paper fields edged in sand, deep green ink, dodo green for what
    // is chosen and for focus, coral for the one action.
    auto rgb = [](int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); };
    auto u = [](ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); };
    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = u(kThemeInk);
    c[ImGuiCol_TextDisabled] = rgb(150, 166, 158);
    c[ImGuiCol_WindowBg] = u(kThemeSand);
    c[ImGuiCol_ChildBg] = u(kThemeBoard);
    c[ImGuiCol_PopupBg] = u(kThemeBoard);
    c[ImGuiCol_Border] = u(kThemeSandDeep);
    c[ImGuiCol_FrameBg] = u(kThemeBoard);
    c[ImGuiCol_FrameBgHovered] = rgb(255, 253, 247);
    c[ImGuiCol_FrameBgActive] = u(kThemeAccentPale);
    c[ImGuiCol_TitleBg] = u(kThemeHeader);
    c[ImGuiCol_TitleBgActive] = u(kThemeHeader);
    c[ImGuiCol_ScrollbarBg] = rgb(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = rgb(222, 206, 174);
    c[ImGuiCol_ScrollbarGrabHovered] = rgb(204, 186, 152);
    c[ImGuiCol_ScrollbarGrabActive] = rgb(184, 165, 130);
    c[ImGuiCol_CheckMark] = u(kThemeHeader);
    c[ImGuiCol_SliderGrab] = u(kThemeHeader);
    c[ImGuiCol_SliderGrabActive] = u(kThemeHeaderSoft);
    c[ImGuiCol_Button] = u(kThemeBoard);  // also a dropdown's arrow box: the same as its frame
    c[ImGuiCol_ButtonHovered] = rgb(255, 253, 247);
    c[ImGuiCol_ButtonActive] = u(kThemeSandDeep);
    c[ImGuiCol_Header] = u(kThemeAccentPale);
    c[ImGuiCol_HeaderHovered] = rgb(255, 210, 192);
    c[ImGuiCol_HeaderActive] = rgb(255, 190, 168);
    c[ImGuiCol_Separator] = u(kThemeSandDeep);
    c[ImGuiCol_Tab] = u(kThemeSand);
    c[ImGuiCol_TabHovered] = u(kThemeAccentPale);
    c[ImGuiCol_TabSelected] = u(kThemeHeader);
    c[ImGuiCol_PlotHistogram] = u(kThemeLeaf);
    c[ImGuiCol_NavCursor] = u(kThemeLagoonDeep);
    c[ImGuiCol_ModalWindowDimBg] = rgb(20, 69, 61, 0.45f);
}

ImU32 theme_shade(ImU32 c, float k) {
    auto ch = [&](int s) {
        float v = float((c >> s) & 0xFF);
        v = k < 1 ? v * k : v + (255 - v) * (k - 1);
        return int(std::clamp(v, 0.0f, 255.0f));
    };
    return IM_COL32(ch(IM_COL32_R_SHIFT), ch(IM_COL32_G_SHIFT), ch(IM_COL32_B_SHIFT), (c >> IM_COL32_A_SHIFT) & 0xFF);
}

ImU32 theme_mix(ImU32 a, ImU32 b, float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    ImVec4 x = ImGui::ColorConvertU32ToFloat4(a), y = ImGui::ColorConvertU32ToFloat4(b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t, x.z + (y.z - x.z) * t,
                                                 x.w + (y.w - x.w) * t));
}

ImU32 theme_ink_on(ImU32 c) {
    float l = (0.299f * float(c & 0xFF) + 0.587f * float((c >> 8) & 0xFF) + 0.114f * float((c >> 16) & 0xFF)) / 255;
    return l > 0.62f ? kThemeInk : kThemeBoard;
}

void theme_leaf(ImDrawList* dl, ImVec2 c, float size, float turn) {
    float cs = std::cos(turn), sn = std::sin(turn), w = size * 0.42f, h = size * 0.5f;
    auto P = [&](float x, float y) { return ImVec2(c.x + x * cs - y * sn, c.y + x * sn + y * cs); };
    dl->PathLineTo(P(0, h));
    dl->PathBezierCubicCurveTo(P(-w * 1.25f, h * 0.35f), P(-w * 0.9f, -h * 0.75f), P(0, -h));
    dl->PathBezierCubicCurveTo(P(w * 0.9f, -h * 0.75f), P(w * 1.25f, h * 0.35f), P(0, h));
    dl->PathFillConvex(kThemeLeaf);
    dl->AddLine(P(0, h * 1.12f), P(0, -h * 0.62f), kThemeLeafDeep, size * 0.055f);
    for (float t : {0.35f, -0.1f}) {
        dl->AddLine(P(0, h * t), P(-w * 0.5f, h * (t - 0.32f)), kThemeLeafDeep, size * 0.04f);
        dl->AddLine(P(0, h * t), P(w * 0.5f, h * (t - 0.32f)), kThemeLeafDeep, size * 0.04f);
    }
}

// The shapes tools/make_emblem.py draws the icons with, which it writes to emblem.inc.
void theme_emblem(ImDrawList* dl, ImVec2 c, float size) {
#include "ui/emblem.inc"
    const float u = size / 16.0f;
    auto P = [&](float x, float y) { return ImVec2(c.x + (x - 8) * u, c.y + (y - 8) * u); };
    // The tile's edges on whole pixels of the screen: sharp. Round circles also on screens with many pixels per unit.
    const float px = std::max(1.0f, ImGui::GetIO().DisplayFramebufferScale.x);
    auto snap = [&](ImVec2 p) { return ImVec2(std::round(p.x * px) / px, std::round(p.y * px) / px); };
    constexpr int kSegments = 24;
    dl->AddRectFilled(snap(P(1, 1)), snap(P(15, 15)), kEmblemTile, 3 * u);
    for (const auto& s : kEmblemShapes) {
        const auto* p = kEmblemPoints + s.first;
        if (s.kind == 'd') {
            dl->AddCircleFilled(P(p[0][0], p[0][1]), s.width * u, s.color, kSegments);
            continue;
        }
        dl->PathClear();
        for (int k = 0; k < s.count; k++) dl->PathLineTo(P(p[k][0], p[k][1]));
        if (s.kind == 'f') {
            dl->PathFillConcave(s.color);
            continue;
        }
        dl->PathStroke(s.color, 0, s.width * u);
        for (int k : {0, s.count - 1})
            dl->AddCircleFilled(P(p[k][0], p[k][1]), s.width * u * 0.5f, s.color, kSegments);
    }
}

void theme_stitch(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float scale) {
    dl->PathRect(a, b, rounding);
    ImVector<ImVec2> pts;
    pts.swap(dl->_Path);
    dl->PathClear();
    if (pts.Size < 2) return;
    pts.push_back(pts[0]);
    const float on = 6 * scale, period = 12 * scale, thick = 2 * scale;
    float d = 0;
    for (int k = 1; k < pts.Size; k++) {
        ImVec2 p = pts[k - 1], q = pts[k];
        float len = std::sqrt((q.x - p.x) * (q.x - p.x) + (q.y - p.y) * (q.y - p.y));
        for (float s = 0; s < len;) {
            float phase = std::fmod(d + s, period), step = std::min(len - s, phase < on ? on - phase : period - phase);
            if (phase < on) {
                float t0 = s / len, t1 = (s + step) / len;
                dl->AddLine(ImVec2(p.x + (q.x - p.x) * t0, p.y + (q.y - p.y) * t0),
                            ImVec2(p.x + (q.x - p.x) * t1, p.y + (q.y - p.y) * t1), kThemeSandDeep, thick);
            }
            s += std::max(step, 0.01f);
        }
        d += len;
    }
}

void theme_dashes(ImDrawList* dl, ImVec2 p, float w, float scale) {
    const float h = 1.25f * scale;
    for (float x = p.x; x + 7 * scale <= p.x + w; x += 14 * scale)
        dl->AddRectFilled(ImVec2(x, p.y), ImVec2(x + 7 * scale, p.y + 2 * h), kThemeSandDeep, h);
}

void theme_lip(ImDrawList* dl, ImVec2 p, ImVec2 size, float lip, float rounding, ImU32 face, ImU32 lip_col, ImU32 border,
               float border_w, bool down, float lift) {
    if (down) lift = 0;
    if (!down)
        dl->AddRectFilled(ImVec2(p.x, p.y + lip - lift), ImVec2(p.x + size.x, p.y + size.y + lip), lip_col, rounding);
    ImVec2 a(p.x, p.y + (down ? lip : -lift)), b(a.x + size.x, a.y + size.y);
    dl->AddRectFilled(a, b, face, rounding);
    if (border_w > 0) dl->AddRect(a, b, border, rounding, 0, border_w);
}

float theme_hover(bool clickable) {
    bool hov = clickable && ImGui::IsItemHovered();
    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    float* v = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID() ^ 0x5eedu, 0.0f);
    float target = hov ? 1.0f : 0.0f;
    *v += (target - *v) * std::min(1.0f, ImGui::GetIO().DeltaTime * 18.0f);
    if (std::fabs(target - *v) < 0.01f) *v = target;
    return *v;
}

bool theme_nav_focused() { return ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible; }

bool theme_button(const char* label, ImVec2 size, ImU32 face) {
    const float h = ImGui::GetFrameHeight(), lip = h * 0.1f;
    const char* end = ImGui::FindRenderedTextEnd(label);
    const ImVec2 ts = ImGui::CalcTextSize(label, end);
    float w = size.x > 0 ? size.x : size.x < 0 ? ImGui::GetContentRegionAvail().x : ts.x + ImGui::GetStyle().FramePadding.x * 2;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
    const bool pressed = ImGui::InvisibleButton(label, ImVec2(w, h + lip), ImGuiButtonFlags_EnableNav);
    ImGui::PopStyleColor();
    const bool enabled = !(ImGui::GetCurrentContext()->LastItemData.ItemFlags & ImGuiItemFlags_Disabled);
    const bool quiet = face == kThemeBoard;
    ImU32 lip_col = face == kThemeSun ? kThemeSunDeep : quiet ? kThemeSandDeep : theme_shade(face, 0.8f);
    ImU32 ink = theme_ink_on(face), border = lip_col;
    const float t = enabled ? theme_hover() : 0.0f;
    const bool down = enabled && ImGui::IsItemActive(), focus = enabled && theme_nav_focused();
    if (!enabled) face = kThemeSandDeep, lip_col = IM_COL32(224, 211, 172, 255), border = lip_col, ink = kThemeInkSoft;
    else face = theme_mix(face, quiet ? kThemeBoard : theme_shade(face, 1.15f), t), border = quiet ? theme_mix(lip_col, kThemeLagoon, t) : lip_col;
    const float lift = down ? 0 : t * lip * 0.6f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float bw = ImGui::GetStyle().FrameBorderSize;
    theme_lip(dl, p, ImVec2(w, h), lip, h * 0.5f, face, lip_col, focus ? kThemeLagoonDeep : border, focus ? bw * 2 : bw,
              down, lift);
    dl->AddText(ImVec2(p.x + (w - ts.x) * 0.5f, p.y + (down ? lip : -lift) + (h - ts.y) * 0.5f), ink, label, end);
    return pressed && enabled;
}

void theme_icon(ImDrawList* dl, int icon, ImVec2 c, float r, ImU32 col) {
    // Lucide's glyph, about the line icons' 1.4 r wide.
    const bool drawn = icon == kIconPlay || icon == kIconUp || icon == kIconDown || icon == kIconTrash ||
                       icon == kIconSpeaker || icon == kIconSpeakerOff;  // not in its subset
    if (g_icon_font && !drawn) {
        const char* g = nullptr;
        switch (icon) {
            case kIconLeaf: g = ICON_LC_LEAF; break;
            case kIconScreen: g = ICON_LC_MONITOR; break;
            case kIconNote: g = ICON_LC_MUSIC; break;
            case kIconController: g = ICON_LC_GAMEPAD_2; break;
            case kIconHouse: g = ICON_LC_HOUSE; break;
            case kIconFolder: g = ICON_LC_FOLDER_OPEN; break;
            case kIconKey: g = ICON_LC_KEY; break;
            case kIconBox: g = ICON_LC_PACKAGE; break;
            case kIconPlus: g = ICON_LC_PLUS; break;
            case kIconCheck: g = ICON_LC_CHECK; break;
            case kIconCross: g = ICON_LC_X; break;
            case kIconGear: g = ICON_LC_SETTINGS; break;
            case kIconGlobe: g = ICON_LC_GLOBE; break;
            case kIconWarning: g = ICON_LC_TRIANGLE_ALERT; break;
            case kIconText: g = ICON_LC_FILE_TEXT; break;
            default: g = ICON_LC_INFO; break;
        }
        const float fs = r * 1.7f;
        const ImVec2 ts = g_icon_font->CalcTextSizeA(fs, FLT_MAX, 0, g);
        dl->AddText(g_icon_font, fs, ImVec2(std::round(c.x - ts.x * 0.5f), std::round(c.y - ts.y * 0.5f)), col, g);
        return;
    }
    float t = std::max(1.5f, r * 0.14f);
    auto P = [&](float x, float y) { return ImVec2(c.x + r * x, c.y + r * y); };
    switch (icon) {
        case kIconLeaf:
            dl->AddBezierQuadratic(P(-0.6f, 0.6f), P(-0.7f, -0.8f), P(0.6f, -0.6f), col, t);
            dl->AddBezierQuadratic(P(-0.6f, 0.6f), P(0.8f, 0.7f), P(0.6f, -0.6f), col, t);
            dl->AddLine(P(-0.6f, 0.6f), P(0.2f, -0.2f), col, t);
            break;
        case kIconScreen:
            dl->AddRect(P(-0.7f, -0.5f), P(0.7f, 0.35f), col, r * 0.12f, 0, t);
            dl->AddLine(P(-0.3f, 0.65f), P(0.3f, 0.65f), col, t);
            break;
        case kIconNote:
            dl->AddCircleFilled(P(-0.3f, 0.45f), r * 0.25f, col);
            dl->AddLine(P(-0.07f, 0.45f), P(-0.07f, -0.6f), col, t);
            dl->AddLine(P(-0.07f, -0.6f), P(0.5f, -0.35f), col, t);
            break;
        case kIconController:
            dl->AddRect(P(-0.75f, -0.35f), P(0.75f, 0.4f), col, r * 0.35f, 0, t);
            dl->AddLine(P(-0.45f, 0), P(-0.15f, 0), col, t);
            dl->AddLine(P(-0.3f, -0.15f), P(-0.3f, 0.15f), col, t);
            dl->AddCircleFilled(P(0.35f, 0), r * 0.1f, col);
            break;
        case kIconHouse:
            dl->AddTriangle(P(0, -0.7f), P(-0.75f, -0.05f), P(0.75f, -0.05f), col, t);
            dl->AddRect(P(-0.5f, -0.05f), P(0.5f, 0.6f), col, 0, 0, t);
            break;
        case kIconFolder:
            dl->AddRect(P(-0.75f, -0.4f), P(0.75f, 0.55f), col, r * 0.12f, 0, t);
            dl->AddLine(P(-0.75f, -0.4f), P(-0.7f, -0.6f), col, t);
            dl->AddLine(P(-0.7f, -0.6f), P(-0.15f, -0.6f), col, t);
            dl->AddLine(P(-0.15f, -0.6f), P(-0.05f, -0.4f), col, t);
            break;
        case kIconKey:
            dl->AddCircle(P(-0.35f, 0), r * 0.32f, col, 0, t);
            dl->AddLine(P(-0.03f, 0), P(0.75f, 0), col, t);
            dl->AddLine(P(0.55f, 0), P(0.55f, 0.3f), col, t);
            dl->AddLine(P(0.75f, 0), P(0.75f, 0.25f), col, t);
            break;
        case kIconBox:
            dl->AddRect(P(-0.65f, -0.3f), P(0.65f, 0.6f), col, r * 0.08f, 0, t);
            dl->AddLine(P(-0.75f, -0.3f), P(0.75f, -0.3f), col, t);
            dl->AddLine(P(0, -0.3f), P(0, 0.6f), col, t);
            dl->AddBezierQuadratic(P(0, -0.3f), P(-0.5f, -0.9f), P(-0.15f, -0.3f), col, t);
            dl->AddBezierQuadratic(P(0, -0.3f), P(0.5f, -0.9f), P(0.15f, -0.3f), col, t);
            break;
        case kIconPlus:
            dl->AddLine(P(-0.55f, 0), P(0.55f, 0), col, t * 1.3f);
            dl->AddLine(P(0, -0.55f), P(0, 0.55f), col, t * 1.3f);
            break;
        case kIconCheck:
            dl->AddLine(P(-0.5f, 0.02f), P(-0.12f, 0.4f), col, t * 1.4f);
            dl->AddLine(P(-0.12f, 0.4f), P(0.55f, -0.38f), col, t * 1.4f);
            break;
        case kIconCross:
            dl->AddLine(P(-0.4f, -0.4f), P(0.4f, 0.4f), col, t * 1.4f);
            dl->AddLine(P(-0.4f, 0.4f), P(0.4f, -0.4f), col, t * 1.4f);
            break;
        case kIconPlay:
            dl->AddTriangleFilled(P(-0.35f, -0.55f), P(-0.35f, 0.55f), P(0.6f, 0), col);
            break;
        case kIconGear:
            for (int k = 0; k < 8; k++) {
                float a = float(k) * 3.14159265f / 4;
                dl->AddLine(P(std::cos(a) * 0.45f, std::sin(a) * 0.45f), P(std::cos(a) * 0.72f, std::sin(a) * 0.72f),
                            col, t * 1.4f);
            }
            dl->AddCircle(c, r * 0.45f, col, 0, t);
            dl->AddCircle(c, r * 0.16f, col, 0, t);
            break;
        case kIconGlobe:
            dl->AddCircle(c, r * 0.7f, col, 0, t);
            dl->AddEllipse(c, ImVec2(r * 0.3f, r * 0.7f), col, 0, 0, t);
            dl->AddLine(P(-0.7f, 0), P(0.7f, 0), col, t);
            break;
        case kIconWarning:
            dl->AddTriangle(P(0, -0.7f), P(-0.75f, 0.6f), P(0.75f, 0.6f), col, t);
            dl->AddLine(P(0, -0.25f), P(0, 0.2f), col, t);
            dl->AddCircleFilled(P(0, 0.4f), t * 0.7f, col);
            break;
        case kIconText:
            dl->AddRect(P(-0.6f, -0.7f), P(0.6f, 0.7f), col, r * 0.1f, 0, t);
            for (float y : {-0.35f, 0.0f, 0.35f}) dl->AddLine(P(-0.35f, y), P(0.35f, y), col, t);
            break;
        case kIconUp:
        case kIconDown: {
            const float y = icon == kIconUp ? -0.6f : 0.6f;
            dl->AddLine(P(0, -y), P(0, y), col, t * 1.3f);
            dl->AddLine(P(-0.45f, y * 0.25f), P(0, y), col, t * 1.3f);
            dl->AddLine(P(0.45f, y * 0.25f), P(0, y), col, t * 1.3f);
            break;
        }
        case kIconTrash:
            dl->AddLine(P(-0.6f, -0.4f), P(0.6f, -0.4f), col, t);
            dl->AddRect(P(-0.22f, -0.7f), P(0.22f, -0.4f), col, 0, 0, t);
            dl->AddLine(P(-0.45f, -0.4f), P(-0.38f, 0.7f), col, t);
            dl->AddLine(P(0.45f, -0.4f), P(0.38f, 0.7f), col, t);
            dl->AddLine(P(-0.38f, 0.7f), P(0.38f, 0.7f), col, t);
            for (float x : {-0.15f, 0.15f}) dl->AddLine(P(x, -0.1f), P(x, 0.42f), col, t);
            break;
        case kIconSpeaker:
        case kIconSpeakerOff:
            dl->AddRectFilled(P(-0.7f, -0.25f), P(-0.38f, 0.25f), col);
            dl->AddQuadFilled(P(-0.4f, -0.25f), P(0.05f, -0.65f), P(0.05f, 0.65f), P(-0.4f, 0.25f), col);
            if (icon == kIconSpeakerOff) {
                dl->AddLine(P(0.3f, -0.3f), P(0.75f, 0.3f), col, t);
                dl->AddLine(P(0.3f, 0.3f), P(0.75f, -0.3f), col, t);
            } else {
                dl->PathArcTo(P(0.05f, 0), r * 0.35f, -0.9f, 0.9f);
                dl->PathStroke(col, 0, t);
                dl->PathArcTo(P(0.05f, 0), r * 0.65f, -0.9f, 0.9f);
                dl->PathStroke(col, 0, t);
            }
            break;
        default:  // info
            dl->AddCircle(c, r * 0.7f, col, 0, t);
            dl->AddLine(P(0, -0.05f), P(0, 0.4f), col, t);
            dl->AddCircleFilled(P(0, -0.32f), t * 0.8f, col);
            break;
    }
}

// ---- Project Dodo's screen ---------------------------------------------------------------------------------------
// Based on the Horizons fork's redesign (ProjectHorizons/Horizons 6799542 by Rafa, MIT): the mechanics of its rows,
// focus, switches, values and key guides; the shapes and colours are Project Dodo's own.

namespace {
float eased(ImGuiID id, float target, float speed = 14.0f) {
    float* v = ImGui::GetStateStorage()->GetFloatRef(id, target);
    *v += (target - *v) * std::min(1.0f, ImGui::GetIO().DeltaTime * speed);
    if (std::fabs(target - *v) < 0.01f) *v = target;
    return *v;
}
ImU32 with_alpha(ImU32 c, float a) {
    return (c & ~IM_COL32_A_MASK) | (ImU32(std::clamp(a, 0.0f, 1.0f) * float((c >> IM_COL32_A_SHIFT) & 0xFF)) << IM_COL32_A_SHIFT);
}
float font_px(ImFont* f) { return f->FontSize * ImGui::GetIO().FontGlobalScale; }
}  // namespace

void theme_header(ImDrawList* dl, ImVec2 a, ImVec2 b, float scale) {
    dl->AddRectFilled(a, b, kThemeHeader);
    // A cream line just above the band's edge and the coral one under it: the emblem's colours, a horizon.
    dl->AddRectFilled(ImVec2(a.x, b.y - 5 * scale), ImVec2(b.x, b.y - 3 * scale), with_alpha(kThemeCream, 0.18f));
    dl->AddRectFilled(ImVec2(a.x, b.y - 3 * scale), b, kThemeAccent);
}

float theme_brand_width(float scale, ImFont* title, ImFont* body, bool tagline) {
    const float ts = font_px(title) * 0.95f, bs = font_px(body) * 0.8f;
    float w = title->CalcTextSizeA(ts, FLT_MAX, 0, "Project Dodo").x;
    if (tagline) w = std::max(w, body->CalcTextSizeA(bs, FLT_MAX, 0, "New Horizons Recomp").x);
    return 48 * scale + 12 * scale + w;
}

float theme_brand(ImDrawList* dl, ImVec2 left_cy, float scale, ImFont* title, ImFont* body, bool tagline) {
    const float e = 48 * scale;
    theme_emblem(dl, ImVec2(left_cy.x + e * 0.5f, left_cy.y), e * 16 / 14);  // the tile 14 of its 16 units
    const float ts = font_px(title) * 0.95f, bs = font_px(body) * 0.8f;
    const ImVec2 n = title->CalcTextSizeA(ts, FLT_MAX, 0, "Project Dodo");
    const float th = n.y + (tagline ? body->CalcTextSizeA(bs, FLT_MAX, 0, "X").y * 0.92f : 0);
    const float x = left_cy.x + e + 12 * scale, y = std::round(left_cy.y - th * 0.5f);
    dl->AddText(title, ts, ImVec2(x, y), kThemeCream, "Project Dodo");
    if (tagline)
        dl->AddText(body, bs, ImVec2(x + 1 * scale, std::round(y + n.y * 0.92f)), with_alpha(kThemeCream, 0.72f),
                    "New Horizons Recomp");
    return theme_brand_width(scale, title, body, tagline);
}

namespace {
// The tabs' sizes: a pill 44 high; an icon tab 52 wide; the open one its icon, a gap and its name; caps 34 high.
struct TabMetrics {
    float h, icon_w, gap, cap_h, cap_pad, open_w;
};
TabMetrics tab_metrics(const char* name, float scale, ImFont* font) {
    TabMetrics m{44 * scale, 52 * scale, 6 * scale, 30 * scale, 10 * scale, 0};
    const float fs = font_px(font) * 0.9f;
    m.open_w = 18 * scale + 22 * scale + 8 * scale + (name ? font->CalcTextSizeA(fs, FLT_MAX, 0, name).x : 0) + 18 * scale;
    return m;
}
float cap_width(const char* key, float scale, ImFont* font) {
    return std::max(30 * scale, font->CalcTextSizeA(font_px(font) * 0.75f, FLT_MAX, 0, key).x + 16 * scale);
}
}  // namespace

float theme_tabs_width(int count, const char* name, const char* l, const char* r, float scale, ImFont* font) {
    const TabMetrics m = tab_metrics(name, scale, font);
    float w = m.open_w + float(count - 1) * (m.icon_w + m.gap);
    if (l && r) w += cap_width(l, scale, font) + cap_width(r, scale, font) + 2 * m.cap_pad;
    return w;
}

int theme_tabs(ImVec2 right_cy, int count, int selected, const int* icons, const char* name, const char* l,
               const char* r, float scale, ImFont* font) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const TabMetrics m = tab_metrics(name, scale, font);
    const bool caps = l && r;
    const float fs = font_px(font) * 0.9f, cfs = font_px(font) * 0.75f;
    float x = right_cy.x - theme_tabs_width(count, name, l, r, scale, font);
    const float top = right_cy.y - m.h * 0.5f;
    int picked = -1;
    auto cap = [&](const char* key, int id, int result) {
        const float w = cap_width(key, scale, font);
        const ImVec2 a(x, right_cy.y - m.cap_h * 0.5f), b(x + w, right_cy.y + m.cap_h * 0.5f);
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(id);
        if (ImGui::InvisibleButton("##cap", ImVec2(w, m.cap_h))) picked = result;
        const float t = theme_hover();
        ImGui::PopID();
        dl->AddRectFilled(a, b, theme_mix(kThemeHeaderSoft, theme_shade(kThemeHeaderSoft, 1.25f), t), 8 * scale);
        dl->AddRect(a, b, with_alpha(kThemeCream, 0.55f), 8 * scale, 0, 1.5f * scale);
        const ImVec2 ks = font->CalcTextSizeA(cfs, FLT_MAX, 0, key);
        dl->AddText(font, cfs, ImVec2(std::round(a.x + (w - ks.x) * 0.5f), std::round(right_cy.y - ks.y * 0.5f)), kThemeCream, key);
        x += w + m.cap_pad;
    };
    if (caps) cap(l, 1, (selected - 1 + count) % count);
    for (int k = 0; k < count; k++) {
        const bool open = k == selected;
        const float w = open ? m.open_w : m.icon_w;
        const ImVec2 a(x, top), b(x + w, top + m.h);
        float t = 0;
        if (caps) {
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(100 + k);
            if (ImGui::InvisibleButton("##tab", ImVec2(w, m.h))) picked = k;
            t = open ? 0.0f : theme_hover();
            ImGui::PopID();
        }
        const ImVec2 ic(a.x + (open ? 18 * scale + 11 * scale : w * 0.5f), top + m.h * 0.5f);
        if (open) {
            dl->AddRectFilled(a, b, kThemeCream, m.h * 0.5f);
            theme_icon(dl, icons[k], ic, 11.5f * scale, kThemeHeader);
            const ImVec2 ns = font->CalcTextSizeA(fs, FLT_MAX, 0, name ? name : "");
            dl->AddText(font, fs, ImVec2(std::round(ic.x + 11 * scale + 8 * scale), std::round(top + (m.h - ns.y) * 0.5f)),
                        kThemeHeader, name ? name : "");
        } else {
            if (t > 0) dl->AddRectFilled(a, b, with_alpha(kThemeCream, 0.14f * t), m.h * 0.5f);
            const bool done = !caps && k < selected;
            if (done) {
                dl->AddCircleFilled(ic, 13 * scale, kThemeLeafDeep);
                theme_icon(dl, kIconCheck, ic, 8 * scale, kThemeCream);
            } else {
                theme_icon(dl, icons[k], ic, 11.5f * scale, theme_mix(with_alpha(kThemeCream, 0.6f), kThemeCream, t));
            }
        }
        x += w + m.gap;
    }
    x += m.cap_pad - m.gap;
    if (caps) cap(r, 2, (selected + 1) % count);
    return picked;
}

void theme_focus_bar(ImDrawList* dl, ImVec2 a, ImVec2 b, float scale) {
    const float r = std::min(14 * scale, (b.y - a.y) * 0.5f);
    dl->AddRectFilled(a, b, kThemeAccentPale, r);
    const float inset = 8 * scale;
    dl->AddRectFilled(ImVec2(a.x + inset, a.y + inset), ImVec2(a.x + inset + 4 * scale, b.y - inset), kThemeAccent, 2 * scale);
}

void theme_rule(ImDrawList* dl, ImVec2 p, float w, float scale) {
    const float h = 2 * scale, lead = std::min(w, 36 * scale);
    dl->AddRectFilled(ImVec2(p.x + lead + 6 * scale, p.y + h * 0.25f), ImVec2(p.x + w, p.y + h * 0.75f), kThemeSandDeep);
    dl->AddRectFilled(p, ImVec2(p.x + lead, p.y + h), kThemeAccent, h * 0.5f);
}

bool theme_nav_driving() {
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    return g.NavCursorVisible && g.NavHighlightItemUnderNav;
}

int theme_value_step(bool pad) {
    auto down = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
    int s = int(down(ImGuiKey_RightArrow)) - int(down(ImGuiKey_LeftArrow));
    if (pad)
        s += int(down(ImGuiKey_GamepadDpadRight) || down(ImGuiKey_GamepadLStickRight)) -
             int(down(ImGuiKey_GamepadDpadLeft) || down(ImGuiKey_GamepadLStickLeft));
    return std::clamp(s, -1, 1);
}

float theme_switch_width(float scale) { return 56 * scale; }

void theme_switch(ImDrawList* dl, ImVec2 a, ImVec2 b, bool on, float scale) {
    const float w = theme_switch_width(scale), h = 30 * scale, cy = std::round((a.y + b.y) * 0.5f);
    const ImVec2 p(b.x - w, cy - h * 0.5f), q(b.x, cy + h * 0.5f);
    const float t = eased(ImGui::GetItemID() ^ 0x5717c4u, on ? 1.0f : 0.0f);
    dl->AddRectFilled(p, q, theme_mix(kThemeDim, kThemeHeader, t), h * 0.5f);
    const float kr = h * 0.5f - 3 * scale;
    const ImVec2 k(p.x + 3 * scale + kr + (w - 6 * scale - 2 * kr) * t, cy);
    dl->AddCircleFilled(ImVec2(k.x, k.y + 1 * scale), kr, IM_COL32(0, 0, 0, 40));
    dl->AddCircleFilled(k, kr, kThemeCream);
    if (t > 0.5f) theme_icon(dl, kIconCheck, k, kr * 0.62f, with_alpha(kThemeHeader, (t - 0.5f) * 2));
}

int theme_value(ImVec2 p, float width, float h, const char* text, ImU32 col, bool arrows, float scale) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* f = ImGui::GetFont();
    const float fs = ImGui::GetFontSize(), chev = 18 * scale, cy = p.y + h * 0.5f;
    float room = width - 2 * chev - 8 * scale;
    std::string shown = text;
    if (f->CalcTextSizeA(fs, FLT_MAX, 0, shown.c_str()).x > room) {  // whole UTF-8 characters, then "…"
        while (!shown.empty() && f->CalcTextSizeA(fs, FLT_MAX, 0, (shown + "\xe2\x80\xa6").c_str()).x > room) {
            shown.pop_back();
            while (!shown.empty() && (uint8_t(shown.back()) & 0xC0) == 0x80) shown.pop_back();
            if (!shown.empty() && uint8_t(shown.back()) >= 0xC0) shown.pop_back();
        }
        shown += "\xe2\x80\xa6";
        if (ImGui::IsMouseHoveringRect(p, ImVec2(p.x + width, p.y + h))) ImGui::SetTooltip("%s", text);
    }
    const ImVec2 ts = f->CalcTextSizeA(fs, FLT_MAX, 0, shown.c_str());
    const float right = p.x + width - chev, tx = right - ts.x;
    dl->AddText(f, fs, ImVec2(std::round(tx), std::round(cy - ts.y * 0.5f)), col, shown.c_str());
    int zone = 0;
    if (arrows) {
        const float a = 5 * scale;
        auto chevron = [&](float x, int dir) {
            const ImVec2 lo(x - chev * 0.5f, p.y), hi(x + chev * 0.5f, p.y + h);
            const bool over = ImGui::IsMouseHoveringRect(lo, hi);
            if (over) zone = dir;
            const ImU32 c = over ? kThemeAccent : kThemeInkSoft;
            dl->AddTriangleFilled(ImVec2(x + a * 0.7f * float(dir), cy), ImVec2(x - a * 0.7f * float(dir), cy - a),
                                  ImVec2(x - a * 0.7f * float(dir), cy + a), c);
        };
        chevron(tx - chev * 0.5f - 4 * scale, -1);
        chevron(right + chev * 0.5f, 1);
    }
    return zone;
}

int theme_choice_list(const char* id, ImVec2 anchor, const std::vector<std::string>& labels, int current, float scale,
                      void (*inside)()) {
    if (!ImGui::IsPopupOpen(id)) return -1;
    const float pitch = ImGui::GetFrameHeight() + 6 * scale, pad = 10 * scale;
    float w = 220 * scale;
    for (const auto& l : labels) w = std::max(w, ImGui::CalcTextSize(l.c_str()).x + 64 * scale);
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    w = std::min(w, ds.x - 16 * scale);
    const float shown = float(std::min<size_t>(labels.size(), 8));
    const float h = std::min(shown * pitch + 2 * pad, ds.y - 16 * scale);
    ImVec2 at(std::clamp(anchor.x - w, 8 * scale, ds.x - w - 8 * scale), anchor.y + 4 * scale);
    if (at.y + h > ds.y - 8 * scale) at.y = std::max(8 * scale, anchor.y - h - ImGui::GetFrameHeight() - 12 * scale);
    ImGui::SetNextWindowPos(at, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.5f * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 16 * scale);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImGui::ColorConvertU32ToFloat4(kThemeSandDeep));
    int picked = -1;
    if (ImGui::BeginPopup(id, ImGuiWindowFlags_NoSavedSettings)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        static ImGuiID opened = 0;  // the current choice gets the focus when the list opens
        const bool appearing = ImGui::IsWindowAppearing();
        for (int k = 0; k < int(labels.size()); k++) {
            ImGui::PushID(k);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float iw = ImGui::GetContentRegionAvail().x;
            ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
            if (ImGui::InvisibleButton("##ch", ImVec2(iw, pitch), ImGuiButtonFlags_EnableNav)) picked = k;
            ImGui::PopStyleColor();
            if (appearing && k == current) ImGui::SetKeyboardFocusHere(-1), ImGui::SetScrollHereY(0.5f), opened = ImGui::GetItemID();
            const bool lit = theme_nav_driving() ? ImGui::IsItemFocused() : ImGui::IsItemHovered();
            theme_hover();
            if (lit) theme_focus_bar(dl, p, ImVec2(p.x + iw, p.y + pitch), scale);
            const ImVec2 ts = ImGui::CalcTextSize(labels[size_t(k)].c_str());
            if (k == current) dl->AddCircleFilled(ImVec2(p.x + 26 * scale, p.y + pitch * 0.5f), 5 * scale, kThemeAccent);
            dl->AddText(ImVec2(p.x + 42 * scale, std::round(p.y + (pitch - ts.y) * 0.5f)), kThemeInk, labels[size_t(k)].c_str());
            ImGui::PopID();
        }
        (void)opened;
        if (inside) inside();
        if (picked >= 0 || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(4);
    return picked;
}

float theme_key_guide_width(const char* key, const char* label, float scale) {
    const float h = 34 * scale, fs = ImGui::GetFontSize() * 0.9f;
    ImFont* f = ImGui::GetFont();
    float w = f->CalcTextSizeA(fs, FLT_MAX, 0, label).x + (*key ? 16 * scale : 32 * scale);
    if (*key) w += 5 * scale + std::max(h - 10 * scale, f->CalcTextSizeA(fs * 0.85f, FLT_MAX, 0, key).x + 14 * scale) + 10 * scale;
    return w;
}

bool theme_key_guide(const char* key, const char* label, ImVec2 right_cy, float scale, float* width, bool nav) {
    const float h = 34 * scale, w = theme_key_guide_width(key, label, scale), fs = ImGui::GetFontSize() * 0.9f;
    ImFont* f = ImGui::GetFont();
    const ImVec2 a(right_cy.x - w, right_cy.y - h * 0.5f), b(right_cy.x, right_cy.y + h * 0.5f);
    ImGui::SetCursorScreenPos(a);
    ImGui::PushID(label);
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0, 0, 0, 0));
    const bool clicked = ImGui::InvisibleButton("##guide", ImVec2(w, h), nav ? ImGuiButtonFlags_EnableNav : 0);
    ImGui::PopStyleColor();
    const float t = std::max(theme_hover(), nav && theme_nav_focused() ? 1.0f : 0.0f);
    const bool down = ImGui::IsItemActive();
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 face = theme_mix(kThemeHeader, kThemeHeaderSoft, t);
    if (down) face = theme_shade(kThemeHeader, 0.85f);
    dl->AddRectFilled(a, b, face, h * 0.5f);
    float x = a.x + (*key ? 5 * scale : 16 * scale);
    if (*key) {
        const float cs = fs * 0.85f, ch = h - 10 * scale;
        const ImVec2 ks = f->CalcTextSizeA(cs, FLT_MAX, 0, key);
        const float cw = std::max(ch, ks.x + 14 * scale);
        const ImVec2 ca(x, right_cy.y - ch * 0.5f), cb(x + cw, right_cy.y + ch * 0.5f);
        dl->AddRectFilled(ca, cb, kThemeCream, ch * 0.5f);
        dl->AddText(f, cs, ImVec2(std::round(ca.x + (cw - ks.x) * 0.5f), std::round(right_cy.y - ks.y * 0.5f)), kThemeHeader, key);
        x += cw + 10 * scale;
    }
    const ImVec2 ls = f->CalcTextSizeA(fs, FLT_MAX, 0, label);
    dl->AddText(f, fs, ImVec2(std::round(x), std::round(right_cy.y - ls.y * 0.5f)), kThemeCream, label);
    if (width) *width = w;
    return clicked;
}

}  // namespace nx::ui
