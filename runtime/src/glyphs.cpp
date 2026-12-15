// Button icons for the player's controller or keyboard (settings: controls.glyphs = auto, switch, xbox, playstation,
// playstation5 or keyboard; auto follows the last device pressed).
//
// ACNH draws every button prompt (dialogs, menus, the key guide) as private-use characters of ParkExt.bfttf, its
// own extension font in Font/ScalableFont.sarc.zs, which every combined font in Font/Fcpx.sarc.zs lists first; the
// shared system fonts (hle_pl.cpp) play no part in them. Every variant of ParkExt is drawn here (glyph_font.cpp) in one
// layout. The game opens the archive once, while booting, into a heap with no room for a variant: it gets the game's
// own icons in that layout (icon_base), and acnh/font_swap.cpp puts the wanted variant in their place from the first
// frames on, and again whenever the device, the style, input.layout or the keys change.
//
// Entry points:
//   std::string glyph_override(const std::string& romfs_path);  // hle_fs.cpp: host path to serve instead, or ""
//   IconFont icon_font_wanted();                                // font_swap.cpp: the variant to show now
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <nx/runtime.h>

#include "config.h"
#include "glyph_font.h"
#include "glyphs.h"
#include "platform.h"
#include "ui/ui.h"

namespace fs = std::filesystem;

namespace nx {

namespace {

// The bindings and their defaults, in kKeyNames order (platform_sdl.cpp, platform_linux.cpp, platform_mac.cpp).
const char* const kBindings[22][2] = {
    {"move_up", "W"},     {"move_down", "S"},  {"move_left", "A"},  {"move_right", "D"},  {"cam_up", "I"},
    {"cam_down", "K"},    {"cam_left", "J"},   {"cam_right", "L"},  {"a", "Space"},       {"b", "Left Shift"},
    {"x", "X"},           {"y", "F"},          {"l", "Q"},          {"r", "E"},           {"zl", "Z"},
    {"zr", "C"},          {"plus", "Return"},  {"minus", "Escape"}, {"dpad_up", "Up"},    {"dpad_down", "Down"},
    {"dpad_left", "Left"}, {"dpad_right", "Right"},
};

struct Want {
    std::string style, layout;
    KeyNames keys;  // keyboard only
    std::string id() const {
        std::string s = style + "/" + layout;
        if (style == "keyboard")
            for (const KeyName& k : keys) s += "/" + k.shown + "=" + k.us;
        return s;
    }
};

Want wanted() {
    Want w;
    w.style = config_get("controls.glyphs", "auto");
    if (w.style == "auto") {
        const std::string kind = plat::controller_kind();
#if defined(__ANDROID__)
        w.style = kind;
#else
        // The last device pressed; before any, the keyboard when no controller is connected.
        const InputDevice d = plat::last_input_device();
        w.style = d == InputDevice::Keyboard || (d == InputDevice::None && kind.empty()) ? "keyboard" : kind;
#endif
        // Pads SDL cannot name mostly follow the Xbox layout and labels (XInput).
        if (w.style == "generic") w.style = "xbox";
    }
#if defined(__ANDROID__)
    if (w.style == "keyboard") w.style = "switch";  // no keyboard bindings here
#endif
    if (w.style != "xbox" && w.style != "playstation" && w.style != "playstation5" && w.style != "keyboard")
        w.style = "switch";
    w.layout = config_get("input.layout", "console") == "xbox" ? "xbox" : "console";
#if !defined(__ANDROID__)
    if (w.style == "keyboard")
        for (int i = 0; i < 22; i++) {
            std::string us = config_get(std::string("input.key.") + kBindings[i][0], kBindings[i][1]);
            if (us.empty()) us = kBindings[i][1];  // as the platforms read it
            w.keys[i] = {ui::ui_key_label(us), us};
        }
#endif
    return w;
}

std::mutex g_lock;
std::shared_ptr<const IconLayout> g_layout;
// Every variant built, by Want::id. Never freed: the game's font engines may still read one that was replaced.
std::map<std::string, std::unique_ptr<const std::string>> g_fonts;
std::map<std::string, uint64_t> g_ids;
bool g_building = false;
IconFont g_shown;  // the last answer of icon_font_wanted
IconFont g_boot;   // the one served at boot

// The variant for w, drawn without the lock (it takes a few milliseconds); empty when it cannot be (logged).
std::string draw(const std::shared_ptr<const IconLayout>& layout, const Want& w) {
    std::string error, ttf = icon_font(*layout, w.style, w.layout, w.style == "keyboard" ? &w.keys : nullptr, &error);
    if (ttf.empty()) log("glyphs: no %s icons (%s)", w.id().c_str(), error.c_str());
    return ttf;
}

// Keeps a drawn variant; with g_lock held.
const std::string* keep(const std::string& id, std::string ttf) {
    if (auto it = g_fonts.find(id); it != g_fonts.end()) return it->second.get();
    if (ttf.empty()) return nullptr;
    const uint64_t n = g_ids.size() + 1;
    g_ids[id] = n;
    return (g_fonts[id] = std::make_unique<const std::string>(std::move(ttf))).get();
}

// A variant not drawn yet, on a thread of its own: the game's thread never waits for one. With g_lock held.
void draw_later(Want w) {
    if (g_building) return;
    g_building = true;
    std::thread([w = std::move(w), layout = g_layout] {
        std::string ttf = draw(layout, w);
        std::lock_guard lk(g_lock);
        keep(w.id(), std::move(ttf));
        g_building = false;
    }).detach();
}

}  // namespace

IconFont icon_font_wanted() {
    Want w = wanted();
    const std::string id = w.id();
    std::lock_guard lk(g_lock);
    if (!g_layout) return {};
    auto it = g_fonts.find(id);
    if (it == g_fonts.end()) {
        draw_later(std::move(w));
        return g_shown;  // the one on screen until this one is ready
    }
    g_shown = {it->second.get(), g_ids[id]};
    return g_shown;
}

IconFont icon_font_at_boot() {
    std::lock_guard lk(g_lock);
    return g_boot;
}

std::string glyph_override(const std::string& romfs_path) {
    if (romfs_path != "Font/ScalableFont.sarc.zs") return {};
    std::lock_guard lk(g_lock);
    static std::string served;  // the game may open the archive more than once
    if (!served.empty()) return served;
    std::string error;
    g_layout = icon_layout(read_game_file(romfs_path), &error);
    if (!g_layout) {
        log("glyphs: no icons (%s); the original ones are shown", error.c_str());
        return {};
    }
    std::string base = icon_base(*g_layout, &error);
    if (base.empty()) {
        log("glyphs: no icons (%s); the original ones are shown", error.c_str());
        return {};
    }
    const std::string* ttf = keep("base", std::move(base));
    const std::string data = icon_archive(*g_layout, *ttf);
    // Written next to the other game data, so that hle_fs.cpp serves it as a file; again only when it changed.
    fs::path p = fs::u8path(plat::data_root()) / "fonts" / "live" / "romfs" / fs::u8path(romfs_path);
    auto s = p.u8string();  // not string(): Windows converts that to the ANSI code page and throws
    std::string host(s.begin(), s.end());
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::string old;
    if (FILE* f = plat::fopen_utf8(host, "rb")) {
        char buf[1 << 16];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) old.append(buf, n);
        std::fclose(f);
    }
    if (!data.empty() && old != data) {
        std::string part = host + ".part";
        FILE* f = plat::fopen_utf8(part, "wb");
        bool written = f && std::fwrite(data.data(), 1, data.size(), f) == data.size();
        if (f) written = std::fclose(f) == 0 && written;
        if (written) fs::rename(fs::u8path(part), p, ec);
        if (!written || ec) {
            if (f) fs::remove(fs::u8path(part), ec);
            log("glyphs: cannot write %s; the original icons are shown", host.c_str());
            return {};
        }
    }
    if (data.empty()) return {};
    g_boot = g_shown = {ttf, g_ids["base"]};
    draw_later(wanted());  // ready for the font manager's first update, which puts it in place
    log("glyphs: the game's icons at boot <- %s", host.c_str());
    return served = host;
}

}  // namespace nx
