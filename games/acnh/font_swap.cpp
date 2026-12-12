// The button icons change while the game runs (glyphs.cpp picks the variant): the font engines' ParkExt is pointed at
// another variant of the same layout, their glyph caches are emptied, and the game's own refresh redraws the text.
//
// - The six engines that load ParkExt (the main text cache's plot engine and three per-core ones, the system font
//   manager's two) all read one buffer, through four fields (runtime dump, 2026-12): the lfnt's data and its TTF
//   reader's base, cmap and loca (types/font.h). Every variant shares the boot one's layout (glyph_font.cpp), so those
//   point into the new buffer at the same offsets. The game's bytes are never written: a reader still on the old
//   buffer reads a whole, valid font, and buffers are never freed (glyphs.cpp).
// - iType keeps glyph bitmaps and advances per font size, and nothing in the game empties that cache. Each engine is
//   used by one thread at a time (the dump never saw two), so the engine's next call empties its ParkExt entries
//   first, on that thread: delete_fs_cache (sdk), never while it holds a glyph (between AcquireGlyphmap and
//   ReleasesGlyph, where it would stop half way with error 0x262).
// - The swap happens at the start of the font manager's update (FUN_7103a0e240, a detour), which runs under both of
//   the font system's locks, when no plot is in flight; setting its reset flag makes that same update reset the texture
//   cache and bump the generation that makes every text box register its glyphs again, widths included.
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>

#include <nx/guest.h>
#include <nx/runtime.h>

#include "acnh_types.h"
#include "glyphs.h"
#include "mods.h"

namespace nx {
namespace {

constexpr int32_t kEntryHeld = 0x262;  // delete_fs_cache: an entry is still referenced

// An engine and every ParkExt it loaded (the game loads its fonts into each engine more than once).
struct ParkFont {
    itype::Engine* engine = nullptr;
    std::array<itype::Lfnt*, 4> lfnts{};
    std::atomic<int> lfnt_count{0};  // published (LoadFont)
    uint64_t seen = 0;               // the swap whose cache entries are gone; the engine's own thread only
    int held = 0;                    // glyphs acquired and not released yet; the engine's own thread only
};
std::array<ParkFont, 8> g_park;
std::atomic<int> g_park_count{0};  // engines published (LoadFont)
std::mutex g_load_lock;            // LoadFont calls, at boot
std::string g_directory;           // the boot font's table directory, which the engines copied at load
uint64_t g_cmap = 0, g_loca = 0;   // its cmap and loca offsets
bool g_off = false;                // a ParkExt that is not ours, or a layout we did not expect: never swap
uint64_t g_applied = 0;            // the variant in place (IconFont::id); the font manager's update only
std::atomic<uint64_t> g_swaps{0};

uint64_t symbol(const char* name) {
    uint64_t a = find_symbol(name);
    if (!a) fatal("font_swap: %s not found", name);
    return a;
}

ParkFont* park_of(uint64_t engine) {
    const int n = g_park_count.load(std::memory_order_acquire);
    for (int i = 0; i < n; i++)
        if (reinterpret_cast<uint64_t>(g_park[i].engine) == engine) return &g_park[i];
    return nullptr;
}

// A TrueType font's offset table and table directory.
std::string directory(const std::string& ttf) {
    if (ttf.size() < 12) return {};
    const size_t n = size_t(uint8_t(ttf[4])) << 8 | uint8_t(ttf[5]);
    return ttf.substr(0, 12 + 16 * n);
}

template <typename T>
void publish(T& field, T value) {
    __atomic_store_n(&field, value, __ATOMIC_RELEASE);  // std::atomic_ref is missing from the NDK's libc++
}

// (this, char* name buffer, const void* data, uint index, uint name buffer size)
void LoadFont(CPU& c) {
    static const uint64_t f = symbol("_ZN2nn6fontll18ScalableFontEngine8LoadFontEPcPKvjj");
    auto* engine = as<itype::Engine>(c.x[0]);
    const uint64_t name = c.x[1], data = c.x[2];
    call(c, f);
    if (c.x[0] != 0 || std::strcmp(as<const char>(name), "ParkExt") != 0) return;
    std::lock_guard lk(g_load_lock);
    auto off = [&](const char* why) {
        if (!g_off) log("font_swap: ParkExt in engine %llx %s: the icons stay as they are at boot",
                        (unsigned long long)reinterpret_cast<uint64_t>(engine), why);
        g_off = true;
    };
    const IconFont boot = icon_font_at_boot();
    if (!boot.ttf || std::memcmp(as<const void>(data), boot.ttf->data(), boot.ttf->size()) != 0)
        return off("is not the one served");
    ParkFont* p = park_of(reinterpret_cast<uint64_t>(engine));
    if (!p) {
        const int n = g_park_count.load();
        if (n == int(g_park.size())) return off("is one engine too many");
        p = &g_park[n];
        p->engine = engine;
        g_park_count.store(n + 1, std::memory_order_release);
    }
    for (itype::Lfnt* l = engine->server->lfnts; l; l = l->next) {
        if (l->data != data) continue;
        const int k = p->lfnt_count.load();
        bool known = false;
        for (int i = 0; i < k; i++) known = known || p->lfnts[i] == l;
        if (known) continue;
        if (!l->ttf || l->ttf->base != data) return off("has no TTF reader where expected");
        const uint64_t cmap = l->ttf->cmap - data, loca = l->ttf->loca - data;
        if (g_directory.empty()) g_directory = directory(*boot.ttf), g_cmap = cmap, g_loca = loca, g_applied = boot.id;
        if (cmap != g_cmap || loca != g_loca) return off("was read with another layout");
        if (k == int(p->lfnts.size())) return off("is loaded too many times");
        p->lfnts[k] = l;
        p->lfnt_count.store(k + 1, std::memory_order_release);
    }
}

// Whether s is a size of one of p's ParkExt fonts.
bool is_park(const ParkFont& p, const itype::Sfnt* s) {
    const int k = p.lfnt_count.load(std::memory_order_acquire);
    for (int i = 0; i < k; i++)
        if (s->lfnt == p.lfnts[i]) return true;
    return false;
}

// Before an engine call that may use the glyph cache: after a swap, the engine's ParkExt entries go first.
void forget_old_glyphs(CPU& c) {
    ParkFont* p = park_of(c.x[0]);
    const uint64_t swaps = g_swaps.load(std::memory_order_acquire);
    if (!p || p->seen == swaps || p->held) return;
    static const uint64_t delete_fs_cache = symbol("delete_fs_cache");
    const CPU saved = c;
    const int32_t error = p->engine->error;
    bool done = true;
    for (itype::Sfnt* s = p->engine->server->sfnts; s; s = s->next) {
        if (!is_park(*p, s)) continue;
        c.x[0] = reinterpret_cast<uint64_t>(p->engine);
        c.x[1] = reinterpret_cast<uint64_t>(s);
        call(c, delete_fs_cache);
        done = done && p->engine->error != kEntryHeld;
    }
    p->engine->error = error;  // the game reads its own calls' errors
    c = saved;
    if (done) p->seen = swaps;
    else log("font_swap: engine %llx still holds a glyph: its old icons go at its next call",
             (unsigned long long)c.x[0]);
}

void CheckGlyphExist(CPU& c) {
    static const uint64_t f = symbol("_ZN2nn6fontll18ScalableFontEngine15CheckGlyphExistEj");
    forget_old_glyphs(c);
    call(c, f);
}
void GetAdvance(CPU& c) {
    static const uint64_t f = symbol("_ZN2nn6fontll18ScalableFontEngine10GetAdvanceEPsS2_PiS3_jt");
    forget_old_glyphs(c);
    call(c, f);
}
void AcquireGlyphmap(CPU& c) {
    static const uint64_t f = symbol("_ZN2nn6fontll18ScalableFontEngine15AcquireGlyphmapEjt");
    forget_old_glyphs(c);
    ParkFont* p = park_of(c.x[0]);
    call(c, f);
    if (p && c.x[0]) p->held++;
}
void ReleasesGlyph(CPU& c) {
    static const uint64_t f = symbol("_ZN2nn6fontll18ScalableFontEngine13ReleasesGlyphEPv");
    ParkFont* p = park_of(c.x[0]);
    call(c, f);
    if (p && p->held) p->held--;
}

NX_HLE("_ZN2nn6fontll18ScalableFontEngine8LoadFontEPcPKvjj", LoadFont);
NX_HLE("_ZN2nn6fontll18ScalableFontEngine15CheckGlyphExistEj", CheckGlyphExist);
NX_HLE("_ZN2nn6fontll18ScalableFontEngine10GetAdvanceEPsS2_PiS3_jt", GetAdvance);
NX_HLE("_ZN2nn6fontll18ScalableFontEngine15AcquireGlyphmapEjt", AcquireGlyphmap);
NX_HLE("_ZN2nn6fontll18ScalableFontEngine13ReleasesGlyphEPv", ReleasesGlyph);

constexpr uint64_t kUpdate = 0x3a0e240;  // FUN_7103a0e240

void swap(acnh::FontManager* m) {
    const int n = g_park_count.load(std::memory_order_acquire);
    if (g_off || !n || m->plot_in_flight) return;
    const IconFont want = icon_font_wanted();
    if (!want.ttf || want.id == g_applied) return;
    g_applied = want.id;
    if (directory(*want.ttf) != g_directory) {
        log("font_swap: icon font #%llu has another table directory: not shown", (unsigned long long)want.id);
        return;
    }
    const uint64_t base = reinterpret_cast<uint64_t>(want.ttf->data());
    for (int i = 0; i < n; i++)
        for (int k = 0; k < g_park[i].lfnt_count.load(std::memory_order_acquire); k++) {
            itype::Lfnt* l = g_park[i].lfnts[k];
            publish(l->ttf->cmap, base + g_cmap);
            publish(l->ttf->loca, base + g_loca);
            publish(l->data, base);
            publish(l->ttf->base, base);
        }
    g_swaps.fetch_add(1, std::memory_order_acq_rel);
    m->reset_requested = true;
    log("font_swap: button icons #%llu in place (frame %llu)", (unsigned long long)want.id,
        (unsigned long long)g_frame.load());
}

// The font manager's update (x0 = the manager), under both of the font system's locks.
void update(CPU& c, uint64_t address, Fn original, int) {
    swap(as<acnh::FontManager>(c.x[0]));
    call_past_detour(c, address, original);
}

}  // namespace

void font_swap_install(uint64_t main) {  // game.cpp, 3.0.3 only
    if (!set_detour(main + kUpdate, update, 0)) log("font_swap: no font manager update at main+%llx", (unsigned long long)kUpdate);
}

}  // namespace nx
