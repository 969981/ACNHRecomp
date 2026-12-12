// glyph_font.h. The port of tools/make_button_glyphs.py's build(): the same code points get the same shapes (sizes,
// cut-outs and labels from the game's label font), and the script says where they come from. Two differences that do
// not change what is drawn: cubic curves become quadratic ones split until they are within one font unit
// (fontTools' Cu2QuPen, max_err 1.0, finds fewer points), and loca is written in its long format.
// The keyboard icons and the layout every variant shares (icon_layout) are only here.
#include "glyph_font.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "nookkit.h"

namespace nx {

namespace {

constexpr const char* kExtFont = "ParkExt.bfttf";
constexpr const char* kLabelFontSuffix = "P_Seurat-B.bfttf";  // the game's label font, by the end of its name
constexpr uint32_t kBfttfMagic = 0x18029A7F;                  // the decoded first word; the stored one is this ^ key
constexpr double K = 0.5522847498;                            // cubic Bezier circle constant
constexpr double kPi = 3.14159265358979323846;

uint16_t be16(const std::string& d, size_t o) { return uint16_t(uint8_t(d[o]) << 8 | uint8_t(d[o + 1])); }
int16_t sbe16(const std::string& d, size_t o) { return int16_t(be16(d, o)); }
uint32_t be32(const std::string& d, size_t o) { return uint32_t(be16(d, o)) << 16 | be16(d, o + 2); }
void put16(std::string& d, size_t o, uint32_t v) {
    d[o] = char(v >> 8);
    d[o + 1] = char(v);
}
void put32(std::string& d, size_t o, uint32_t v) {
    put16(d, o, v >> 16);
    put16(d, o + 2, v & 0xFFFF);
}
void add16(std::string& d, uint32_t v) {
    d.append(2, '\0');
    put16(d, d.size() - 2, v);
}
uint32_t le32(const std::string& d, size_t o) {
    return uint32_t(uint8_t(d[o])) | uint32_t(uint8_t(d[o + 1])) << 8 | uint32_t(uint8_t(d[o + 2])) << 16 |
           uint32_t(uint8_t(d[o + 3])) << 24;
}
void putle32(std::string& d, size_t o, uint32_t v) {
    for (int k = 0; k < 4; k++) d[o + k] = char(v >> (8 * k));
}
uint32_t bswap(uint32_t v) { return v >> 24 | (v >> 8 & 0xFF00) | (v << 8 & 0xFF0000) | v << 24; }

// ---- BFTTF: {magic, size} then the font, as little-endian words XORed with a key; the size word is big-endian ----

bool bfttf_decode(const std::string& b, std::string& ttf, uint32_t& key) {
    if (b.size() < 8) return false;
    key = le32(b, 0) ^ kBfttfMagic;
    uint32_t size = bswap(le32(b, 4) ^ key);
    size_t words = (b.size() - 8) / 4;
    if (size > words * 4) return false;
    ttf.assign(words * 4, '\0');
    for (size_t k = 0; k < words; k++) putle32(ttf, 4 * k, le32(b, 8 + 4 * k) ^ key);
    ttf.resize(size);
    return true;
}

std::string bfttf_encode(std::string ttf, uint32_t key) {
    uint32_t size = uint32_t(ttf.size());
    ttf.resize((ttf.size() + 3) / 4 * 4, '\0');
    std::string out(8 + ttf.size(), '\0');
    putle32(out, 0, kBfttfMagic ^ key);
    putle32(out, 4, bswap(size) ^ key);
    for (size_t k = 0; k < ttf.size() / 4; k++) putle32(out, 8 + 4 * k, le32(ttf, 4 * k) ^ key);
    return out;
}

// ---- TrueType ------------------------------------------------------------------------------------------------------

struct Pt {
    double x, y;
    bool on;
};
using Contour = std::vector<Pt>;
using Outline = std::vector<Contour>;

struct Ttf {
    uint32_t version = 0;
    std::map<std::string, std::string> tables;  // by tag: a std::map keeps them in the ascending order sfnt wants
    uint16_t glyphs = 0, hmetrics = 0;
    int loca_format = 0;

    bool parse(const std::string& d) {
        if (d.size() < 12) return false;
        version = be32(d, 0);
        size_t n = be16(d, 4);
        if (12 + 16 * n > d.size()) return false;
        for (size_t k = 0; k < n; k++) {
            size_t r = 12 + 16 * k, off = be32(d, r + 8), len = be32(d, r + 12);
            if (off > d.size() || len > d.size() - off) return false;
            tables[d.substr(r, 4)] = d.substr(off, len);
        }
        for (const char* t : {"head", "maxp", "hhea", "hmtx", "loca", "glyf", "cmap"})
            if (!tables.count(t)) return false;
        if (tables["head"].size() < 54 || tables["maxp"].size() < 6 || tables["hhea"].size() < 36) return false;
        loca_format = sbe16(tables["head"], 50);
        glyphs = be16(tables["maxp"], 4);
        hmetrics = be16(tables["hhea"], 34);
        return hmetrics >= 1 && hmetrics <= glyphs &&
               tables["loca"].size() >= (size_t(glyphs) + 1) * (loca_format ? 4 : 2) &&
               tables["hmtx"].size() >= 4 * size_t(hmetrics) + 2 * size_t(glyphs - hmetrics);
    }

    size_t loca(uint32_t gid) const {
        const std::string& l = tables.at("loca");
        return loca_format ? be32(l, 4 * gid) : size_t(be16(l, 2 * gid)) * 2;
    }
    std::string glyph(uint32_t gid) const {
        const std::string& g = tables.at("glyf");
        if (gid >= glyphs) return {};
        size_t s = loca(gid), e = loca(gid + 1);
        return s < e && e <= g.size() ? g.substr(s, e - s) : std::string();
    }
    uint16_t advance(uint32_t gid) const { return be16(tables.at("hmtx"), 4 * std::min<uint32_t>(gid, hmetrics - 1)); }
    size_t lsb_at(uint32_t gid) const { return gid < hmetrics ? 4 * gid + 2 : 4 * hmetrics + 2 * (gid - hmetrics); }

    // cmap format 4 (Unicode BMP): the glyph of a code point, 0 when none.
    uint16_t gid_of(uint32_t cp) const {
        const std::string& c = tables.at("cmap");
        if (cp > 0xFFFF || c.size() < 4) return 0;
        size_t n = be16(c, 2);
        for (size_t k = 0; k < n && 4 + 8 * k + 8 <= c.size(); k++) {
            size_t r = 4 + 8 * k, s = be32(c, r + 4);
            uint16_t platform = be16(c, r), encoding = be16(c, r + 2);
            if (!((platform == 3 && encoding == 1) || (platform == 0 && encoding == 3))) continue;
            if (s + 14 > c.size() || be16(c, s) != 4) continue;
            size_t seg2 = be16(c, s + 6), ends = s + 14, starts = ends + seg2 + 2, deltas = starts + seg2,
                   ranges = deltas + seg2;
            if (ranges + seg2 > c.size()) return 0;
            for (size_t i = 0; i < seg2; i += 2) {
                if (cp > be16(c, ends + i)) continue;
                uint16_t start = be16(c, starts + i), delta = be16(c, deltas + i), ro = be16(c, ranges + i);
                if (cp < start) return 0;
                if (!ro) return uint16_t(cp + delta);
                size_t at = ranges + i + ro + 2 * (cp - start);
                if (at + 2 > c.size()) return 0;
                uint16_t g = be16(c, at);
                return g ? uint16_t(g + delta) : 0;
            }
            return 0;
        }
        return 0;
    }
};

// A simple glyph's contours; false for a composite one or bad data.
// shortcut: no composite glyphs; the label font's Latin letters and digits are all simple (3.0.3), add them if one is.
bool decode(const std::string& g, Outline& out) {
    out.clear();
    if (g.empty()) return true;
    if (g.size() < 10 || sbe16(g, 0) < 0) return false;
    size_t nc = size_t(sbe16(g, 0)), p = 10;
    auto need = [&](size_t n) { return p + n <= g.size(); };
    if (!need(2 * nc + 2)) return false;
    std::vector<size_t> ends(nc);
    for (size_t k = 0; k < nc; k++) ends[k] = be16(g, p + 2 * k);
    p += 2 * nc;
    size_t points = nc ? ends.back() + 1 : 0;
    p += 2 + be16(g, p);  // the instructions
    std::vector<uint8_t> flags;
    while (flags.size() < points) {
        if (!need(1)) return false;
        uint8_t f = uint8_t(g[p++]);
        flags.push_back(f);
        if (f & 8) {
            if (!need(1)) return false;
            for (int r = uint8_t(g[p++]); r > 0 && flags.size() < points; r--) flags.push_back(f);
        }
    }
    std::vector<double> xy[2];
    for (int axis = 0; axis < 2; axis++) {
        const uint8_t is_short = axis ? 4 : 2, same = axis ? 0x20 : 0x10;
        int v = 0;
        for (uint8_t f : flags) {
            if (f & is_short) {
                if (!need(1)) return false;
                int d = uint8_t(g[p++]);
                v += f & same ? d : -d;
            } else if (!(f & same)) {
                if (!need(2)) return false;
                v += sbe16(g, p);
                p += 2;
            }
            xy[axis].push_back(v);
        }
    }
    size_t first = 0;
    for (size_t e : ends) {
        if (e < first || e >= points) return false;
        Contour c;
        for (size_t k = first; k <= e; k++) c.push_back({xy[0][k], xy[1][k], bool(flags[k] & 1)});
        out.push_back(std::move(c));
        first = e + 1;
    }
    return true;
}

struct Box {
    double x0, y0, x1, y1;
};

// A simple glyph (no instructions), padded to 4 bytes; *bounds gets its rounded box (TrueType's: all points).
std::string encode(const Outline& o, std::array<int, 4>* bounds) {
    std::vector<std::array<int, 3>> pts;  // x, y, on
    std::string g(10, '\0');
    for (const Contour& c : o) {
        for (const Pt& p : c) pts.push_back({int(std::floor(p.x + 0.5)), int(std::floor(p.y + 0.5)), p.on ? 1 : 0});
        add16(g, uint32_t(pts.size() - 1));
    }
    std::array<int, 4> b = {0, 0, 0, 0};
    if (!pts.empty()) b = {pts[0][0], pts[0][1], pts[0][0], pts[0][1]};
    for (auto& p : pts) b = {std::min(b[0], p[0]), std::min(b[1], p[1]), std::max(b[2], p[0]), std::max(b[3], p[1])};
    put16(g, 0, uint32_t(o.size()));
    for (int k = 0; k < 4; k++) put16(g, 2 + 2 * k, uint16_t(b[k]));
    add16(g, 0);  // no instructions
    for (auto& p : pts) g += char(p[2]);
    for (int axis = 0; axis < 2; axis++) {
        int v = 0;
        for (auto& p : pts) add16(g, uint16_t(p[axis] - v)), v = p[axis];
    }
    g.resize((g.size() + 3) / 4 * 4, '\0');
    *bounds = b;
    return g;
}

uint32_t checksum(const std::string& d) {
    uint32_t sum = 0;
    for (size_t k = 0; k < d.size(); k += 4) {
        uint32_t w = 0;
        for (size_t j = 0; j < 4; j++) w = w << 8 | (k + j < d.size() ? uint8_t(d[k + j]) : 0);
        sum += w;
    }
    return sum;
}

// A glyph that replaces one of ParkExt's: its outline (encoded) and left side bearing. It keeps the old one's advance.
struct NewGlyph {
    std::string data;
    int lsb = 0;
};
using Replaced = std::map<uint16_t, NewGlyph>;

// What every variant shares: each icon glyph's slot in glyf (bytes; the others keep their own size), head's box and
// maxp's point and contour counts.
struct Shared {
    std::map<uint16_t, size_t> slots;
    int16_t box[4] = {0, 0, 0, 0};
    uint16_t points = 0, contours = 0;
};

size_t pad4(size_t n) { return (n + 3) / 4 * 4; }

// The font with some glyphs replaced, in the shared layout: glyf and loca (long) rebuilt with every slotted glyph
// padded to its slot, head's box and maxp's counts the shared ones, DSIG (a signature over the old tables) dropped,
// post cut to its header (format 3: no glyph names), checksums made again. glyf's data comes last. Empty when a glyph
// does not fit its slot.
// base: the glyphs keep their own size instead, while the directory still gives glyf its length in the shared
// layout; the font then ends where its glyphs do. The game loads it into a heap sized for its own font (see icon_base).
std::string rebuild(Ttf f, const Replaced& replaced, const Shared& shared, bool base = false) {
    std::string glyf, loca;
    size_t glyf_length = 0;  // in the shared layout
    std::string& hmtx = f.tables["hmtx"];
    for (uint32_t gid = 0; gid < f.glyphs; gid++) {
        auto it = replaced.find(uint16_t(gid));
        std::string g = it != replaced.end() ? it->second.data : f.glyph(gid);
        if (it != replaced.end()) put16(hmtx, f.lsb_at(gid), uint16_t(it->second.lsb));
        auto slot = shared.slots.find(uint16_t(gid));
        size_t size = slot != shared.slots.end() ? slot->second : pad4(g.size());
        if (g.size() > size) return {};
        glyf_length += size;
        g.resize(base ? pad4(g.size()) : size, '\0');  // zeros after a glyph's points are never read (loca gives where the next one starts)
        loca.append(4, '\0');
        put32(loca, loca.size() - 4, uint32_t(glyf.size()));
        glyf += g;
    }
    loca.append(4, '\0');
    put32(loca, loca.size() - 4, uint32_t(glyf.size()));
    f.tables["glyf"] = glyf;
    f.tables["loca"] = loca;
    f.tables.erase("DSIG");
    if (std::string& post = f.tables["post"]; post.size() > 32) {
        post.resize(32);
        put32(post, 0, 0x00030000);
    }

    // head's checkSumAdjustment and the directory's checksums of glyf, hmtx and loca stay 0: a checksum over the glyphs
    // would differ between variants, which must share every byte the font engine copies when it loads the font.
    std::string& head = f.tables["head"];
    put32(head, 8, 0);
    for (int k = 0; k < 4; k++) put16(head, 36 + 2 * k, uint16_t(shared.box[k]));
    put16(head, 50, 1);
    std::string& maxp = f.tables["maxp"];
    if (be32(maxp, 0) == 0x00010000 && maxp.size() >= 10) {
        put16(maxp, 6, shared.points);
        put16(maxp, 8, shared.contours);
    }

    size_t n = f.tables.size(), pow2 = 1, log2 = 0;
    while (pow2 * 2 <= n) pow2 *= 2, log2++;
    std::string out(12 + 16 * n, '\0');
    put32(out, 0, f.version);
    put16(out, 4, uint32_t(n));
    put16(out, 6, uint32_t(16 * pow2));
    put16(out, 8, uint32_t(log2));
    put16(out, 10, uint32_t(16 * n - 16 * pow2));
    // The directory in tag order, the data with glyf last: only its length differs between the base and the variants.
    size_t k = 0, at = out.size();
    for (auto& [tag, data] : f.tables) {
        size_t r = 12 + 16 * k++;
        out.replace(r, 4, tag);
        put32(out, r + 4, tag == "glyf" || tag == "hmtx" || tag == "loca" ? 0 : checksum(data));
        put32(out, r + 12, uint32_t(tag == "glyf" ? glyf_length : data.size()));
        if (tag != "glyf") put32(out, r + 8, uint32_t(at)), at += pad4(data.size());
    }
    k = 0;
    for (auto& [tag, data] : f.tables) {
        if (tag == "glyf") put32(out, 12 + 16 * k + 8, uint32_t(at));
        k++;
    }
    for (auto& [tag, data] : f.tables)
        if (tag != "glyf") out += data, out.resize(pad4(out.size()), '\0');
    return out + glyf;
}

// ---- drawing -------------------------------------------------------------------------------------------------------
// TrueType fills by non-zero winding: clockwise contours fill, counter-clockwise ones cut. Cut-outs never overlap each
// other (two overlapping holes would wind to -1 and fill again), so every symbol is drawn as disjoint pieces.

struct P {
    double x, y;
};

std::vector<P> rot(const std::vector<P>& pts, double deg, double cx, double cy) {
    double c = std::cos(deg * kPi / 180), s = std::sin(deg * kPi / 180);
    std::vector<P> out;
    for (const P& p : pts) out.push_back({cx + p.x * c - p.y * s, cy + p.x * s + p.y * c});
    return out;
}

// A plus sign around (0, 0): arm reach a, half thickness t; clockwise.
std::vector<P> plus_pts(double a, double t) {
    return {{-t, a}, {t, a}, {t, t}, {a, t}, {a, -t}, {t, -t}, {t, -a}, {-t, -a}, {-t, -t}, {-a, -t}, {-a, t}, {-t, t}};
}

class Pen {
public:
    Outline out;

    // A contour as it is (quadratic points), or reversed into a hole.
    void add(Contour c, bool hole) {
        if (hole && c.size() > 1) std::reverse(c.begin() + 1, c.end());
        out.push_back(std::move(c));
    }

    void circle(double cx, double cy, double r, bool hole = false) {
        double k = K * r;
        move(cx + r, cy);
        cubic({cx + r, cy - k}, {cx + k, cy - r}, {cx, cy - r});
        cubic({cx - k, cy - r}, {cx - r, cy - k}, {cx - r, cy});
        cubic({cx - r, cy + k}, {cx - k, cy + r}, {cx, cy + r});
        cubic({cx + k, cy + r}, {cx + r, cy + k}, {cx + r, cy});
        close(hole);
    }

    // radii: top left, top right, bottom right, bottom left.
    void rrect(double x0, double y0, double x1, double y1, std::array<double, 4> radii, bool hole = false) {
        double lim = std::min(x1 - x0, y1 - y0) / 2;
        for (double& r : radii) r = std::max(0.0, std::min(r, lim));
        auto [tl, tr, br, bl] = radii;
        move(x0, y0 + bl);
        line(x0, y1 - tl);
        if (tl) cubic({x0, y1 - tl + K * tl}, {x0 + tl - K * tl, y1}, {x0 + tl, y1});
        line(x1 - tr, y1);
        if (tr) cubic({x1 - tr + K * tr, y1}, {x1, y1 - tr + K * tr}, {x1, y1 - tr});
        line(x1, y0 + br);
        if (br) cubic({x1, y0 + br - K * br}, {x1 - br + K * br, y0}, {x1 - br, y0});
        line(x0 + bl, y0);
        if (bl) cubic({x0 + bl - K * bl, y0}, {x0, y0 + bl - K * bl}, {x0, y0 + bl});
        close(hole);
    }
    void rrect(double x0, double y0, double x1, double y1, double r, bool hole = false) {
        rrect(x0, y0, x1, y1, {r, r, r, r}, hole);
    }

    // pts clockwise (fills); hole cuts the same shape out.
    void poly(const std::vector<P>& pts, bool hole = false) {
        move(pts[0].x, pts[0].y);
        for (size_t k = 1; k < pts.size(); k++) line(pts[k].x, pts[k].y);
        close(hole);
    }

private:
    Contour cur;

    void move(double x, double y) { cur = {{x, y, true}}; }
    void line(double x, double y) { cur.push_back({x, y, true}); }
    // As quadratics: n equal pieces, each one quadratic whose distance from its piece is at most
    // sqrt(3)/36 |p3 - 3 p2 + 3 p1 - p0| / n^3, below one font unit.
    void cubic(P p1, P p2, P p3) {
        P p0{cur.back().x, cur.back().y};
        double dx = p3.x - 3 * p2.x + 3 * p1.x - p0.x, dy = p3.y - 3 * p2.y + 3 * p1.y - p0.y;
        double err = std::hypot(dx, dy) * std::sqrt(3.0) / 36;
        int n = 1;
        while (err / (double(n) * n * n) > 1.0 && n < 64) n++;
        auto at = [&](double t) {
            double u = 1 - t;
            return P{u * u * u * p0.x + 3 * u * u * t * p1.x + 3 * u * t * t * p2.x + t * t * t * p3.x,
                     u * u * u * p0.y + 3 * u * u * t * p1.y + 3 * u * t * t * p2.y + t * t * t * p3.y};
        };
        auto slope = [&](double t) {
            double u = 1 - t;
            return P{3 * (u * u * (p1.x - p0.x) + 2 * u * t * (p2.x - p1.x) + t * t * (p3.x - p2.x)),
                     3 * (u * u * (p1.y - p0.y) + 2 * u * t * (p2.y - p1.y) + t * t * (p3.y - p2.y))};
        };
        for (int k = 0; k < n; k++) {
            double t0 = double(k) / n, t1 = double(k + 1) / n, h = (t1 - t0) / 3;
            P q0 = at(t0), q3 = at(t1), d0 = slope(t0), d3 = slope(t1);
            P q1{q0.x + h * d0.x, q0.y + h * d0.y}, q2{q3.x - h * d3.x, q3.y - h * d3.y};
            cur.push_back({(3 * (q1.x + q2.x) - q0.x - q3.x) / 4, (3 * (q1.y + q2.y) - q0.y - q3.y) / 4, false});
            cur.push_back({q3.x, q3.y, true});
        }
        cur.back() = {p3.x, p3.y, true};
    }
    void close(bool hole) {
        if (cur.size() > 1 && cur.back().on && cur.back().x == cur[0].x && cur.back().y == cur[0].y) cur.pop_back();
        add(std::move(cur), hole);
        cur.clear();
    }
};

// UTF-8 to code points (a bad byte becomes U+FFFD).
std::u32string utf8(const std::string& s) {
    std::u32string out;
    for (size_t k = 0; k < s.size();) {
        uint8_t b = uint8_t(s[k]);
        int n = b < 0x80 ? 0 : (b >> 5) == 6 ? 1 : (b >> 4) == 14 ? 2 : (b >> 3) == 30 ? 3 : -1;
        if (n < 0 || k + n >= s.size()) {
            out += U'�', k++;
            continue;
        }
        char32_t c = n == 0 ? b : b & (0x3F >> n);
        for (int j = 1; j <= n; j++) c = c << 6 | (uint8_t(s[k + j]) & 0x3F);
        out += c;
        k += n + 1;
    }
    return out;
}

// Letters for the icons, from the game's own font (scaled to a cap height, centred on a point).
struct Labels {
    const Ttf& font;
    double cap = 0;

    explicit Labels(const Ttf& f) : font(f) {
        Outline h;
        if (decode(font.glyph(font.gid_of('H')), h))
            for (auto& c : h)
                for (auto& p : c) cap = std::max(cap, p.y);
    }

    // Every character of s has a simple glyph here.
    bool can_draw(const std::string& s) const {
        Outline o;
        for (char32_t c : utf8(s))
            if (uint16_t gid = font.gid_of(c); !gid || !decode(font.glyph(gid), o)) return false;
        return true;
    }

    double width(const std::string& s, double cap_h) const {
        const std::u32string u = utf8(s);
        double w = 0;
        for (char32_t c : u) w += font.advance(font.gid_of(c));
        return cap_h / cap * (w - 0.04 * cap * double(u.size() - 1));
    }

    bool draw(Pen& pen, const std::string& s, double cx, double cy, double cap_h, bool hole) const {
        double k = cap_h / cap, x = -width(s, cap_h) / (2 * k);
        for (char32_t c : utf8(s)) {
            uint16_t gid = font.gid_of(c);
            Outline o;
            if (!gid || !decode(font.glyph(gid), o)) return false;
            for (Contour& con : o) {
                for (Pt& p : con) p = {k * p.x + cx + x * k, k * p.y + cy - cap_h / 2, p.on};
                pen.add(std::move(con), hole);
            }
            x += font.advance(gid) - 0.04 * cap;
        }
        return true;
    }
};

// A box is the replaced glyph's own bounds, so the new icon sits where the old one did.

// A round face button: a letter (Xbox) or a PlayStation symbol, cut out of a disc or inside a ring.
Outline face(const Box& b, const std::string& label, bool solid, const Labels& labels) {
    double cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2, r = std::min(b.x1 - b.x0, b.y1 - b.y0) / 2;
    Pen pen;
    double t = 0.17 * r;
    pen.circle(cx, cy, r);
    if (!solid) pen.circle(cx, cy, r - t, true);
    bool cut = solid;  // the symbol is a hole in a disc, ink in a ring
    if (label == "cross") {
        pen.poly(rot(plus_pts(0.56 * r, 0.11 * r), 45, cx, cy), cut);
    } else if (label == "circle") {
        pen.circle(cx, cy, 0.48 * r, cut);
        pen.circle(cx, cy, 0.48 * r - 0.2 * r, !cut);
    } else if (label == "square") {
        double a = 0.44 * r, w = 0.19 * r;
        pen.rrect(cx - a, cy - a, cx + a, cy + a, 0.06 * r, cut);
        pen.rrect(cx - a + w, cy - a + w, cx + a - w, cy + a - w, 0, !cut);
    } else if (label == "triangle") {
        auto tri = [&](double rr) {  // clockwise, pointing up, centred on its centroid (a touch below cy)
            std::vector<P> pts;
            for (double a : {90.0, -30.0, 210.0})
                pts.push_back({cx + rr * std::cos(a * kPi / 180), cy - 0.04 * r + rr * std::sin(a * kPi / 180)});
            return pts;
        };
        pen.poly(tri(0.62 * r), cut);
        pen.poly(tri(0.62 * r - 0.19 * r * 2), !cut);  // inset by the stroke (inradius = R/2)
    } else {
        labels.draw(pen, label, cx, cy, 1.05 * r, cut);
    }
    return pen.out;
}

// LB/RB/L1/R1 as a rounded bar; LT/RT/L2/R2 as a trigger (round on top, square below), label inside.
Outline shoulder(const Box& b, const std::string& label, bool trigger, bool solid, const Labels& labels) {
    double h = b.y1 - b.y0, t = 0.085 * h;
    std::array<double, 4> radii = {0.22 * h, 0.22 * h, 0.22 * h, 0.22 * h};
    if (trigger) radii = {0.42 * h, 0.42 * h, 0.08 * h, 0.08 * h};
    Pen pen;
    pen.rrect(b.x0, b.y0, b.x1, b.y1, radii);
    if (!solid) {
        std::array<double, 4> inner;
        for (int k = 0; k < 4; k++) inner[k] = std::max(0.0, radii[k] - t);
        pen.rrect(b.x0 + t, b.y0 + t, b.x1 - t, b.y1 - t, inner, true);
    }
    double cap = std::min(0.52 * h, 0.72 * (b.x1 - b.x0 - 2 * t) / std::max(1e-6, labels.width(label, 1.0)));
    labels.draw(pen, label, (b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2 - (trigger ? 0.03 * h : 0), cap, solid);
    return pen.out;
}

// Menu/View (Xbox): in a disc ("disc"), a ring ("ring") or alone ("bare", "bare ring"). Options/Share/Create
// (PlayStation) are the pad's upright pill, which is their own frame: solid with the symbol cut out, or outlined in the ring set
// ("ring", "bare ring").
Outline system_button(const Box& b, const std::string& kind, const std::string& frame) {
    double cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2, r = std::min(b.x1 - b.x0, b.y1 - b.y0) / 2;
    Pen pen;
    const bool pill = kind == "options" || kind == "share" || kind == "create";
    if (!pill && frame == "disc") {
        pen.circle(cx, cy, r);
    } else if (!pill && frame == "ring") {
        pen.circle(cx, cy, r);
        pen.circle(cx, cy, 0.83 * r, true);
    } else {
        r *= pill ? 1.6 : 1.25;  // alone, the symbol takes the whole box; the pill as tall as the disc it replaces
    }
    bool cut = !pill && frame == "disc";
    double s = 0.5 * r;  // the symbol's half size
    if (pill) {
        const double hw = 0.82 * s, hh = 1.25 * s, w = 0.18 * s;
        pen.rrect(cx - hw, cy - hh, cx + hw, cy + hh, hw);
        if (frame == "ring" || frame == "bare ring") pen.rrect(cx - hw + w, cy - hh + w, cx + hw - w, cy + hh - w, hw - w, true);
        else cut = true;
    }
    if (kind == "menu" || kind == "options") {
        // three bars; Options' are shorter and sit in the pill, as on the pad
        double half = kind == "menu" ? s : 0.45 * s, th = 0.13 * r;
        for (double dy : {-0.62 * s, 0.0, 0.62 * s})
            pen.rrect(cx - half, cy + dy - th / 2, cx + half, cy + dy + th / 2, th / 2, cut);
    } else if (kind == "view") {
        // two overlapping windows: the front one solid, the back one only where it shows
        double q = 0.68 * s, d = 0.5 * s, t = 0.13 * r, g = 0.1 * r;
        double bx0 = cx - q - d / 2, by0 = cy - q + d / 2;  // back square, up and to the left
        double fx0 = bx0 + d, fy0 = by0 - d, side = 2 * q;
        pen.rrect(fx0, fy0, fx0 + side, fy0 + side, 0.05 * r, cut);
        for (const Box& e : {Box{bx0, by0 + side - t, bx0 + side, by0 + side},                 // top edge
                             Box{bx0, by0, bx0 + t, by0 + side - t},                           // left edge
                             Box{bx0 + t, by0, fx0 - g, by0 + t},                              // bottom, up to the front
                             Box{bx0 + side - t, fy0 + side + g, bx0 + side, by0 + side - t}})  // right edge, above it
            if (e.x1 > e.x0 && e.y1 > e.y0) pen.rrect(e.x0, e.y0, e.x1, e.y1, 0, cut);
    } else if (kind == "share") {
        // an arrow pointing up out of a tray (DualShock 4)
        double t = 0.12 * r;
        pen.poly({{cx, cy + 0.85 * s}, {cx + 0.5 * s, cy + 0.3 * s}, {cx + t / 2, cy + 0.3 * s},
                  {cx + t / 2, cy - 0.45 * s}, {cx - t / 2, cy - 0.45 * s}, {cx - t / 2, cy + 0.3 * s},
                  {cx - 0.5 * s, cy + 0.3 * s}},
                 cut);
        pen.rrect(cx - 0.5 * s, cy - 0.85 * s, cx + 0.5 * s, cy - 0.85 * s + t, t / 2, cut);
    } else if (kind == "create") {
        // three strokes fanning up from one point below the pill's middle (DualSense)
        double t = 0.045 * r, oy = cy - 0.65 * s;
        // a stroke with round ends from d0 to d1 straight up from (0, 0), clockwise; one contour, so cut-outs never
        // overlap
        auto stroke = [&](double d0, double d1) {
            std::vector<P> pts;
            for (int k = 0; k <= 8; k++) pts.push_back({-t * std::cos(k * kPi / 8), d1 + t * std::sin(k * kPi / 8)});
            for (int k = 0; k <= 8; k++) pts.push_back({t * std::cos(k * kPi / 8), d0 - t * std::sin(k * kPi / 8)});
            return pts;
        };
        pen.poly(rot(stroke(0.35 * s, 1.0 * s), 0, cx, oy), cut);
        for (double a : {36.0, -36.0}) pen.poly(rot(stroke(0.4 * s, 0.78 * s), a, cx, oy), cut);
    }
    return pen.out;
}

double dir_angle(char d) { return d == 'r' ? 0 : d == 'u' ? 90 : d == 'l' ? 180 : 270; }

// A cross: style "line" outlined, "fill" solid; lit arms filled in an outlined cross; arrows drawn on (line) or cut
// out of (fill or lit) the arms they name.
Outline dpad(const Box& b, bool fill, const std::string& lit, const std::string& arrows) {
    double cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2;
    double a = std::min(b.x1 - b.x0, b.y1 - b.y0) / 2;  // arm reach
    double w = 0.40 * a, t = 0.13 * a, g = 0.06 * a;     // half arm width, outline, gap to a lit arm
    Pen pen;
    pen.poly(rot(plus_pts(a, w), 0, cx, cy));
    if (!fill) pen.poly(rot(plus_pts(a - t, w - t), 0, cx, cy), true);
    double lw = w - t - g;  // a lit arm's half width
    for (char d : lit) pen.poly(rot({{lw, lw}, {a - t - g, lw}, {a - t - g, -lw}, {lw, -lw}}, dir_angle(d), cx, cy));
    for (char d : arrows) {
        bool in_lit = lit.find(d) != std::string::npos;
        double hw = in_lit ? 0.62 * lw : 0.75 * (w - t), m = 0.66 * a;
        std::vector<P> tri = {{m + 0.55 * hw, 0}, {m - 0.55 * hw, -hw}, {m - 0.55 * hw, hw}};  // pointing outwards
        pen.poly(rot(tri, dir_angle(d), cx, cy), fill || in_lit);
    }
    return pen.out;
}

// ---- styles (make_button_glyphs.py: LAYOUTS ... DPAD, plan) ---------------------------------------------------------

// Which physical button presses each of the game's face buttons, per input.layout (platform_sdl.cpp's sample_input).
std::string position(const std::string& layout, const std::string& game) {
    static const std::map<std::string, std::map<std::string, std::string>> layouts = {
        {"console", {{"A", "east"}, {"B", "south"}, {"X", "north"}, {"Y", "west"}}},
        {"xbox", {{"A", "south"}, {"B", "east"}, {"X", "north"}, {"Y", "west"}}}};
    return layouts.at(layout).at(game);
}
// What each controller prints on its face buttons, by position, and on the buttons that do not move with the layout.
const std::map<std::string, std::map<std::string, std::string>> kFaceLabels = {
    {"switch", {{"east", "A"}, {"south", "B"}, {"north", "X"}, {"west", "Y"}}},
    {"xbox", {{"south", "A"}, {"east", "B"}, {"west", "X"}, {"north", "Y"}}},
    {"playstation", {{"south", "cross"}, {"east", "circle"}, {"west", "square"}, {"north", "triangle"}}},
    {"playstation5", {{"south", "cross"}, {"east", "circle"}, {"west", "square"}, {"north", "triangle"}}}};
const std::map<std::string, std::map<std::string, std::string>> kOtherLabels = {
    {"xbox", {{"L", "LB"}, {"R", "RB"}, {"ZL", "LT"}, {"ZR", "RT"}, {"plus", "menu"}, {"minus", "view"}}},
    {"playstation", {{"L", "L1"}, {"R", "R1"}, {"ZL", "L2"}, {"ZR", "R2"}, {"plus", "options"}, {"minus", "share"}}},
    {"playstation5", {{"L", "L1"}, {"R", "R1"}, {"ZL", "L2"}, {"ZR", "R2"}, {"plus", "options"}, {"minus", "create"}}}};

// ParkExt code points by the game button they show: the solid set (E0Ex) and the outlined one (E0Ax).
const std::map<std::string, std::pair<uint32_t, uint32_t>> kFace = {
    {"A", {0xE0E0, 0xE0A0}}, {"B", {0xE0E1, 0xE0A1}}, {"X", {0xE0E2, 0xE0A2}}, {"Y", {0xE0E3, 0xE0A3}}};
const std::map<std::string, std::pair<uint32_t, uint32_t>> kShoulder = {
    {"L", {0xE0E4, 0xE0A4}}, {"R", {0xE0E5, 0xE0A5}}, {"ZL", {0xE0E6, 0xE0A6}}, {"ZR", {0xE0E7, 0xE0A7}}};
// + and -: in a disc (filled, outlined) and bare (filled, outlined).
const std::map<std::string, std::vector<std::pair<uint32_t, const char*>>> kSystem = {
    {"plus", {{0xE0EF, "disc"}, {0xE0B3, "ring"}, {0xE0F1, "bare"}, {0xE0B5, "bare ring"}}},
    {"minus", {{0xE0F0, "disc"}, {0xE0B4, "ring"}, {0xE0F2, "bare"}, {0xE0B6, "bare ring"}}}};
struct DpadSpec {
    uint32_t cp;
    bool fill;
    const char* lit;
    const char* arrows;
};
const DpadSpec kDpad[] = {
    {0xE0AA, false, "", ""},    {0xE0AB, false, "r", ""},  {0xE0AC, false, "d", ""},  {0xE0AD, false, "u", ""},
    {0xE0AE, false, "l", ""},   {0xE0EA, true, "", ""},    {0xE0CA, false, "", "rd"}, {0xE0CB, false, "", "lr"},
    {0xE0CC, false, "", "ur"},  {0xE0CD, false, "", "ld"}, {0xE0CE, false, "", "ud"}, {0xE0CF, false, "", "ul"},
    {0xE23F, true, "", "udlr"}, {0xE240, false, "r", "r"}, {0xE241, false, "d", "d"}, {0xE242, false, "u", "u"},
    {0xE243, false, "l", "l"},  {0xE0EB, true, "", "u"},   {0xE0EC, true, "", "d"},   {0xE0ED, true, "", "l"},
    {0xE0EE, true, "", "r"},    {0xE0AF, false, "", "u"},  {0xE0B0, false, "", "d"},  {0xE0B1, false, "", "l"},
    {0xE0B2, false, "", "r"}};

// ---- keyboard ------------------------------------------------------------------------------------------------------
// A key is a keycap with its name: solid with the name cut out, or outlined with a thicker bottom edge and the name
// inked. Every key keeps the width of the glyph it replaces: the game lays many icons out in text panes of a fixed
// size (LKeyGuideParts: the icon in T_Icon_00, its label at a fixed x), so a wider one would run into its label. The
// arrow keys and the keys with long names show a symbol instead; the sticks and the d-pad are four small caps in an
// inverted T.

constexpr size_t kMaxLabel = 4;         // characters on a key; longer names are shortened, then cut
constexpr size_t kMaxClusterLabel = 1;  // on the small keys of a stick or the d-pad
// Key names are drawn in Latin, Greek and Cyrillic only (what keyboard layouts name their letters with); the label
// font also has CJK, whose most complex characters would make every key's room in the font ten times larger.
constexpr char32_t kLabelEnd = 0x530;

// KeyNames indices (kKeyNames order in platform_sdl.cpp).
enum Key : int {
    kMoveUp, kMoveDown, kMoveLeft, kMoveRight, kCamUp, kCamDown, kCamLeft, kCamRight,
    kKeyA, kKeyB, kKeyX, kKeyY, kKeyL, kKeyR, kKeyZL, kKeyZR, kKeyPlus, kKeyMinus,
    kPadUp, kPadDown, kPadLeft, kPadRight,
};
// A cluster's keys: up, left, down, right (the order of the inverted T's positions below).
using Cluster = std::array<int, 4>;
constexpr Cluster kMoveKeys = {kMoveUp, kMoveLeft, kMoveDown, kMoveRight};
constexpr Cluster kCamKeys = {kCamUp, kCamLeft, kCamDown, kCamRight};
constexpr Cluster kPadKeys = {kPadUp, kPadLeft, kPadDown, kPadRight};

std::string utf8_of(char32_t c) {
    std::string s;
    if (c < 0x80) {
        s += char(c);
    } else if (c < 0x800) {
        s += char(0xC0 | c >> 6), s += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        s += char(0xE0 | c >> 12), s += char(0x80 | (c >> 6 & 0x3F)), s += char(0x80 | (c & 0x3F));
    } else {
        s += char(0xF0 | c >> 18), s += char(0x80 | (c >> 12 & 0x3F)), s += char(0x80 | (c >> 6 & 0x3F)),
            s += char(0x80 | (c & 0x3F));
    }
    return s;
}

// The keys that show a symbol instead of their name: the arrows (u d l r: a direction), Space (s), Shift (S), Enter
// (e), Backspace (b), Tab (t) and Caps Lock (c); 0 for the others.
char mark_of(const KeyName& k) {
    static const std::map<std::string, char> kMarks = {
        {"Up", 'u'},          {"Down", 'd'},         {"Left", 'l'},   {"Right", 'r'},          {"Space", 's'},
        {"Left Shift", 'S'},  {"Right Shift", 'S'},  {"Return", 'e'}, {"Keypad Enter", 'e'},   {"Backspace", 'b'},
        {"Tab", 't'},         {"CapsLock", 'c'}};
    if (k.shown.empty()) return 0;
    for (const std::string* n : {&k.us, &k.shown})
        if (auto it = kMarks.find(*n); it != kMarks.end()) return it->second;
    return 0;
}
bool is_arrow(char mark) { return mark == 'u' || mark == 'd' || mark == 'l' || mark == 'r'; }

// The name on a key: shortened, cut to `max` characters, the US name when the label font cannot draw the shown one;
// "" when the key is not bound.
std::string key_label(const KeyName& k, const Labels& labels, size_t max) {
    static const std::map<std::string, std::string> kShort = {
        {"Escape", "Esc"},   {"Left Ctrl", "Ctrl"}, {"Right Ctrl", "Ctrl"}, {"Left Alt", "Alt"},
        {"Right Alt", "Alt"}, {"Delete", "Del"},     {"Insert", "Ins"},     {"PageUp", "PgUp"},
        {"PageDown", "PgDn"}, {"Left GUI", "Win"},   {"Right GUI", "Win"}};
    if (k.shown.empty()) return {};
    for (const std::string* n : {&k.shown, &k.us}) {
        std::string s = *n;
        if (auto it = kShort.find(s); it != kShort.end()) s = it->second;
        else if (s.rfind("Keypad ", 0) == 0) s = (max > 3 ? "Num" : "") + s.substr(7);  // a small key: the digit
        std::u32string u = utf8(s);
        if (u.size() > max) u.resize(max);
        s.clear();
        bool ok = !u.empty();
        for (char32_t c : u) s += utf8_of(c), ok = ok && c < kLabelEnd;
        if (ok && labels.can_draw(s)) return s;
    }
    return "?";
}

// pts as a filled shape, or cut out (hole), whichever way they were listed.
void shape(Pen& pen, std::vector<P> pts, bool hole) {
    double area = 0;
    for (size_t i = 0; i < pts.size(); i++) {
        const P &a = pts[i], &b = pts[(i + 1) % pts.size()];
        area += a.x * b.y - b.x * a.y;
    }
    if (area > 0) std::reverse(pts.begin(), pts.end());  // Pen::poly fills clockwise ones (y up)
    pen.poly(pts, hole);
}

// pts moved d inward along every edge (a ring's inner side): each corner where its two edges, moved, meet.
std::vector<P> inset(const std::vector<P>& pts, double d) {
    double area = 0;
    for (size_t i = 0; i < pts.size(); i++) area += pts[i].x * pts[(i + 1) % pts.size()].y - pts[(i + 1) % pts.size()].x * pts[i].y;
    const double side = area > 0 ? 1 : -1;  // the inward normal of a counter-clockwise edge is on its left
    const size_t n = pts.size();
    std::vector<P> out(n);
    for (size_t i = 0; i < n; i++) {
        const P &a = pts[(i + n - 1) % n], &b = pts[i], &c = pts[(i + 1) % n];
        auto moved = [&](const P& p, const P& q) {
            double dx = q.x - p.x, dy = q.y - p.y, l = std::hypot(dx, dy);
            P nrm{-dy / l * side * d, dx / l * side * d};
            return std::array<P, 2>{P{p.x + nrm.x, p.y + nrm.y}, P{q.x + nrm.x, q.y + nrm.y}};
        };
        auto [p1, p2] = moved(a, b);
        auto [q1, q2] = moved(b, c);
        double d1x = p2.x - p1.x, d1y = p2.y - p1.y, d2x = q2.x - q1.x, d2y = q2.y - q1.y;
        double den = d1x * d2y - d1y * d2x;
        double t = std::abs(den) < 1e-9 ? 1 : ((q1.x - p1.x) * d2y - (q1.y - p1.y) * d2x) / den;
        out[i] = {p1.x + t * d1x, p1.y + t * d1y};
    }
    return out;
}

// A key's symbol centred on (cx, cy), about s tall: inked, or cut out of a solid key (cut).
void symbol(Pen& pen, char mark, double cx, double cy, double s, bool cut) {
    auto at = [&](std::vector<P> pts) {
        for (P& p : pts) p = {cx + p.x * s, cy + p.y * s};
        return pts;
    };
    const double th = 0.15;  // stroke, in s
    // An arrow pointing left: its tip at x0, the head reaching hx, the stem to x1, around y.
    auto left_arrow = [&](double x0, double hx, double x1, double y, double half) {
        return at({{x0, y}, {hx, y + half}, {hx, y + th / 2}, {x1, y + th / 2}, {x1, y - th / 2}, {hx, y - th / 2},
                   {hx, y - half}});
    };
    // An outlined arrow pointing up (Shift, Caps Lock), its tip at top, its stem down to bottom.
    auto hollow_up = [&](double top, double bottom) {
        double base = top - 0.45;
        std::vector<P> o = at({{0, top}, {0.45, base}, {0.2, base}, {0.2, bottom}, {-0.2, bottom}, {-0.2, base},
                               {-0.45, base}});
        shape(pen, o, cut);
        shape(pen, inset(o, th * s * 0.8), !cut);
    };
    switch (mark) {
        case 's':  // a bracket open at the top
            shape(pen, at({{-0.55, 0.15}, {-0.55, -0.2}, {0.55, -0.2}, {0.55, 0.15}, {0.55 - th, 0.15},
                           {0.55 - th, -0.2 + th}, {-0.55 + th, -0.2 + th}, {-0.55 + th, 0.15}}),
                  cut);
            break;
        case 'S': hollow_up(0.5, -0.45); break;
        case 'c':
            hollow_up(0.55, -0.15);
            shape(pen, at({{-0.2, -0.3}, {0.2, -0.3}, {0.2, -0.3 - th}, {-0.2, -0.3 - th}}), cut);
            break;
        case 'e':  // down from the top right, then left to an arrowhead
            shape(pen, at({{0.45, 0.45}, {0.45, -0.1 - th / 2}, {-0.2, -0.1 - th / 2}, {-0.2, -0.38}, {-0.5, -0.1},
                           {-0.2, 0.18}, {-0.2, -0.1 + th / 2}, {0.45 - th, -0.1 + th / 2}, {0.45 - th, 0.45}}),
                  cut);
            break;
        case 'b': shape(pen, left_arrow(-0.55, -0.2, 0.55, 0, 0.3), cut); break;
        case 't': {  // an arrow pointing right, against a bar
            std::vector<P> a = left_arrow(-0.35, -0.05, 0.6, 0, 0.3);
            for (P& p : a) p.x = 2 * cx - p.x + 0.05 * s;
            shape(pen, a, cut);
            shape(pen, at({{0.45, 0.32}, {0.45 + th, 0.32}, {0.45 + th, -0.32}, {0.45, -0.32}}), cut);
            break;
        }
    }
}

// A keycap over [x0, x1] x [y0, y1]. lip: the thicker bottom edge (the small keys of a cluster have none).
void keycap(Pen& pen, const Labels& labels, double x0, double y0, double x1, double y1, const std::string& label,
            char mark, bool solid, bool lip) {
    double h = y1 - y0, r = 0.2 * h, t = 0.08 * h, b = lip ? 0.17 * h : t;
    pen.rrect(x0, y0, x1, y1, r);
    if (!solid) pen.rrect(x0 + t, y0 + b, x1 - t, y1 - t, std::max(0.0, r - t), true);
    double fx0 = x0 + t, fy0 = y0 + b, fx1 = x1 - t, fy1 = y1 - t, cx = (fx0 + fx1) / 2, cy = (fy0 + fy1) / 2;
    if (is_arrow(mark)) {
        double a = 0.22 * h;
        pen.poly(rot({{0.55 * a, 0}, {-0.45 * a, -0.6 * a}, {-0.45 * a, 0.6 * a}}, dir_angle(mark), cx, cy), solid);
        return;
    }
    if (mark) {
        symbol(pen, mark, cx, cy, std::min(0.5 * h, 0.75 * (fx1 - fx0)), solid);
        return;
    }
    double cap = utf8(label).size() == 1 ? 0.5 * h : 0.34 * h;
    cap = std::min(cap, 0.82 * (fx1 - fx0) / std::max(1e-6, labels.width(label, 1.0)));
    labels.draw(pen, label, cx, cy, cap, solid);
}

// Four small keys in an inverted T, as large as fits in b and centred in it: up on top, left, down and right below.
// lit: the directions ("udlr") drawn solid; solid_all: every key.
void cluster(Pen& pen, const Labels& labels, const Box& b, const std::array<std::string, 4>& names,
             const std::array<char, 4>& marks, const std::string& lit, bool solid_all) {
    double w = b.x1 - b.x0, h = b.y1 - b.y0, g = 0.04 * h;
    double k = std::min((w - 2 * g) / 3, (h - g) / 2);
    double x0 = b.x0 + (w - 3 * k - 2 * g) / 2, y0 = b.y0 + (h - 2 * k - g) / 2;
    const P at[4] = {{x0 + k + g, y0 + k + g}, {x0, y0}, {x0 + k + g, y0}, {x0 + 2 * (k + g), y0}};
    const char dirs[4] = {'u', 'l', 'd', 'r'};
    for (int i = 0; i < 4; i++)
        keycap(pen, labels, at[i].x, at[i].y, at[i].x + k, at[i].y + k, names[i], marks[i],
               solid_all || lit.find(dirs[i]) != std::string::npos, false);
}

// ---- styles (make_button_glyphs.py: LAYOUTS ... DPAD, plan) ---------------------------------------------------------

// The bounds of cp's glyph in ParkExt.
bool box_of(const Ttf& ext, uint32_t cp, Box& b) {
    std::string g = ext.glyph(ext.gid_of(cp));
    if (g.size() < 10) return false;
    b = {double(sbe16(g, 2)), double(sbe16(g, 4)), double(sbe16(g, 6)), double(sbe16(g, 8))};
    return true;
}

// The keyboard's stick icons: code point, keys, directions lit, all keys solid.
struct StickSpec {
    uint32_t cp;
    const Cluster* keys;
    const char* lit;
    bool solid;
};
const StickSpec kSticks[] = {
    {0xE0C0, &kMoveKeys, "", false}, {0xE0C1, &kMoveKeys, "", false}, {0xE0C2, &kCamKeys, "", false},
    {0xE100, &kMoveKeys, "", true},  {0xE101, &kMoveKeys, "", true},  {0xE102, &kCamKeys, "", true},
    // a stick with arrows left and right (E230-E232) or up and down (E233-E235), outlined and solid (+6)
    {0xE230, &kMoveKeys, "lr", false}, {0xE231, &kMoveKeys, "lr", false}, {0xE232, &kCamKeys, "lr", false},
    {0xE233, &kMoveKeys, "ud", false}, {0xE234, &kMoveKeys, "ud", false}, {0xE235, &kCamKeys, "ud", false},
    {0xE236, &kMoveKeys, "lr", false}, {0xE237, &kMoveKeys, "lr", false}, {0xE238, &kCamKeys, "lr", false},
    {0xE239, &kMoveKeys, "ud", false}, {0xE23A, &kMoveKeys, "ud", false}, {0xE23B, &kCamKeys, "ud", false}};

// The glyphs of ParkExt a style replaces (gid -> new glyph). keys: the keyboard's (required for it).
Replaced draw_style(const Ttf& ext, const Labels& labels, const std::string& style, const std::string& layout,
                    const KeyNames* keys) {
    Replaced replaced;
    // The glyph of cp becomes `o`.
    auto put = [&](uint32_t cp, const Outline& o) {
        uint16_t gid = ext.gid_of(cp);
        if (!gid) return;  // not in this font version: nothing to replace
        std::array<int, 4> bounds;
        std::string data = encode(o, &bounds);
        replaced[gid] = {std::move(data), bounds[0]};
    };
    auto draw = [&](uint32_t cp, uint32_t box_cp, auto&& paint) {
        Box b;
        if (!ext.gid_of(cp) || !box_of(ext, box_cp, b)) return;
        put(cp, paint(b));
    };

    if (style == "switch") {
        // The original icons, moved to the button that now does the job: with the xbox layout the game's A is the
        // pad's bottom button, which a Switch pad labels B.
        for (auto& [game, cps] : kFace) {
            std::string src;
            for (auto& [g, _] : kFace)
                if (position("console", g) == position(layout, game)) src = g;
            if (src == game) continue;
            // shortcut: the advance is not copied (the face icons share one in 3.0.3's ParkExt)
            auto copy = [&](uint32_t to, uint32_t from) {
                uint16_t gid = ext.gid_of(from), to_gid = ext.gid_of(to);
                if (gid && to_gid) replaced[to_gid] = {ext.glyph(gid), sbe16(ext.tables.at("hmtx"), ext.lsb_at(gid))};
            };
            copy(cps.first, kFace.at(src).first);
            copy(cps.second, kFace.at(src).second);
        }
    } else if (style == "keyboard") {
        // A key in the box of the glyph it replaces.
        auto key = [&](uint32_t cp, uint32_t box_cp, int k, bool solid) {
            Box b;
            char mark = mark_of((*keys)[k]);
            std::string label = mark ? std::string() : key_label((*keys)[k], labels, kMaxLabel);
            if (!ext.gid_of(cp) || !box_of(ext, box_cp, b) || (label.empty() && !mark)) return;
            Pen pen;
            keycap(pen, labels, b.x0, b.y0, b.x1, b.y1, label, mark, solid, true);
            put(cp, pen.out);
        };
        // Four keys in the box of the glyph cp replaces; nothing when one of them is not bound.
        auto keys4 = [&](uint32_t cp, const Cluster& which, const std::string& lit, bool solid_all) {
            Box b;
            if (!ext.gid_of(cp) || !box_of(ext, cp, b)) return;
            std::array<std::string, 4> names;
            std::array<char, 4> marks;
            for (int i = 0; i < 4; i++) {
                marks[i] = mark_of((*keys)[which[i]]);
                names[i] = marks[i] ? std::string() : key_label((*keys)[which[i]], labels, kMaxClusterLabel);
                if (names[i].empty() && !marks[i]) return;
            }
            Pen pen;
            cluster(pen, labels, b, names, marks, lit, solid_all);
            put(cp, pen.out);
        };
        const std::map<std::string, int> button = {{"A", kKeyA},   {"B", kKeyB},   {"X", kKeyX},   {"Y", kKeyY},
                                                   {"L", kKeyL},   {"R", kKeyR},   {"ZL", kKeyZL}, {"ZR", kKeyZR},
                                                   {"plus", kKeyPlus}, {"minus", kKeyMinus}};
        for (auto* set : {&kFace, &kShoulder})
            for (auto& [game, cps] : *set) {
                key(cps.first, cps.first, button.at(game), true);
                key(cps.second, cps.second, button.at(game), false);
            }
        for (auto& [game, cps] : kSystem)
            for (auto& [cp, frame] : cps) {
                const std::string f = frame;
                key(cp, f.rfind("bare", 0) == 0 ? 0xE0F1 : cp, button.at(game), f == "disc" || f == "bare");
            }
        for (const DpadSpec& d : kDpad) {
            std::string lit = d.lit;
            for (const char* a = d.arrows; *a; a++)
                if (lit.find(*a) == std::string::npos) lit += *a;
            if (lit.size() == 1) {  // one direction: just that key
                const int k = lit[0] == 'u' ? kPadUp : lit[0] == 'd' ? kPadDown : lit[0] == 'l' ? kPadLeft : kPadRight;
                key(d.cp, d.cp, k, d.fill);
            } else {
                keys4(d.cp, kPadKeys, lit, d.fill && lit.empty());
            }
        }
        for (const StickSpec& s : kSticks) keys4(s.cp, *s.keys, s.lit, s.solid);
    } else {
        for (auto& [game, cps] : kFace) {
            const std::string& label = kFaceLabels.at(style).at(position(layout, game));
            draw(cps.first, cps.first, [&](const Box& b) { return face(b, label, true, labels); });
            draw(cps.second, cps.second, [&](const Box& b) { return face(b, label, false, labels); });
        }
        for (auto& [game, cps] : kShoulder) {
            const std::string& label = kOtherLabels.at(style).at(game);
            bool trigger = game[0] == 'Z';
            draw(cps.first, cps.first, [&](const Box& b) { return shoulder(b, label, trigger, true, labels); });
            draw(cps.second, cps.second, [&](const Box& b) { return shoulder(b, label, trigger, false, labels); });
        }
        for (auto& [game, cps] : kSystem) {
            const std::string& kind = kOtherLabels.at(style).at(game);
            for (auto& entry : cps) {
                const std::string frame = entry.second;
                // a bare minus is a flat bar: its replacement gets the bare plus's square box instead
                draw(entry.first, frame.rfind("bare", 0) == 0 ? 0xE0F1 : entry.first,
                     [&](const Box& b) { return system_button(b, kind, frame); });
            }
        }
        for (const DpadSpec& d : kDpad)
            draw(d.cp, d.cp, [&](const Box& b) { return dpad(b, d.fill, d.lit, d.arrows); });
    }
    return replaced;
}

// A simple glyph's contour and point counts (0, 0 for an empty or composite one).
std::pair<uint32_t, uint32_t> counts(const std::string& g) {
    if (g.size() < 12 || sbe16(g, 0) <= 0) return {0, 0};
    uint32_t c = uint32_t(sbe16(g, 0));
    return {c, g.size() >= 10 + 2 * c ? be16(g, 10 + 2 * (c - 1)) + 1u : 0u};
}

}  // namespace

struct IconLayout {
    std::string sarc_zs;
    uint32_t key = 0;
    Ttf ext, label;
    size_t game_size = 0;            // the game's own ParkExt (TrueType bytes)
    std::unique_ptr<Labels> labels;  // over `label`: the layout does not move once made
    Shared shared;
};

std::shared_ptr<const IconLayout> icon_layout(const std::string& sarc_zs, std::string* error) {
    auto fail = [&](const std::string& e) {
        if (error) *error = e;
        return std::shared_ptr<const IconLayout>();
    };
    std::string label_name;
    for (const std::string& n : nookkit::archive_files(sarc_zs))
        if (n.size() >= std::string(kLabelFontSuffix).size() &&
            n.compare(n.size() - std::string(kLabelFontSuffix).size(), std::string::npos, kLabelFontSuffix) == 0)
            label_name = n;
    std::string ext_b = nookkit::archive_file(sarc_zs, kExtFont), label_b = nookkit::archive_file(sarc_zs, label_name);
    if (ext_b.empty() || label_b.empty()) return fail("the archive has no ParkExt.bfttf or *P_Seurat-B.bfttf");
    auto l = std::make_shared<IconLayout>();
    std::string ext_ttf, label_ttf;
    uint32_t label_key = 0;
    if (!bfttf_decode(ext_b, ext_ttf, l->key) || !bfttf_decode(label_b, label_ttf, label_key) ||
        !l->ext.parse(ext_ttf) || !l->label.parse(label_ttf))
        return fail("its fonts are not TrueType fonts with glyf outlines");
    l->sarc_zs = sarc_zs;
    l->game_size = ext_ttf.size();
    l->labels = std::make_unique<Labels>(l->label);
    const Ttf& ext = l->ext;
    const Labels& labels = *l->labels;
    if (labels.cap <= 0) return fail("the label font has no H");

    // Every glyph's box and the font's own counts, then every variant's glyphs: their slots, boxes and counts.
    Shared& s = l->shared;
    s.box[0] = s.box[1] = INT16_MAX;
    s.box[2] = s.box[3] = INT16_MIN;
    s.points = be16(ext.tables.at("maxp"), 6);
    s.contours = be16(ext.tables.at("maxp"), 8);
    auto add_box = [&](const std::string& g) {
        if (g.size() >= 10 && sbe16(g, 0) != 0)
            for (int k = 0; k < 4; k++)
                s.box[k] = k < 2 ? std::min(s.box[k], sbe16(g, 2 + 2 * k)) : std::max(s.box[k], sbe16(g, 2 + 2 * k));
    };
    for (uint32_t gid = 0; gid < ext.glyphs; gid++) add_box(ext.glyph(gid));
    auto add = [&](const Replaced& r) {
        for (auto& [gid, g] : r) {
            size_t& slot = s.slots[gid];
            slot = std::max({slot, pad4(g.data.size()), pad4(ext.glyph(gid).size())});
            auto [c, p] = counts(g.data);
            s.points = uint16_t(std::max<uint32_t>(s.points, p));
            s.contours = uint16_t(std::max<uint32_t>(s.contours, c));
            add_box(g.data);
        }
    };
    for (const char* style : {"switch", "xbox", "playstation", "playstation5"})
        for (const char* layout : {"console", "xbox"}) add(draw_style(ext, labels, style, layout, nullptr));

    // The keyboard's worst case: every key named with kMaxLabel of the label font's character with the most points,
    // then of the one with the most contours, then each key with a symbol. A key's shape does not depend on its name,
    // and each key of a cluster is drawn on its own, so any names give at most the most points and the most contours
    // of those runs; a glyph is then at most 12 + 2 contours + 5 points bytes (header, end points, no instructions, a
    // flag and two 2-byte coordinates a point).
    char32_t most_points = 'W', most_contours = 'W';
    uint32_t best_p = 0, best_c = 0;
    for (char32_t c = 0x20; c < kLabelEnd; c++) {
        uint16_t gid = l->label.gid_of(c);
        Outline o;
        if (!gid || !decode(l->label.glyph(gid), o) || o.empty()) continue;
        uint32_t p = 0;
        for (auto& con : o) p += uint32_t(con.size());
        if (p > best_p) best_p = p, most_points = c;
        if (o.size() > best_c) best_c = uint32_t(o.size()), most_contours = c;
    }
    auto run = [&](const std::string& name) {
        KeyNames keys;
        keys.fill(KeyName{name, name});
        return draw_style(ext, labels, "keyboard", "console", &keys);
    };
    std::vector<std::string> names;
    for (char32_t c : {most_points, most_contours}) {
        std::string name;
        for (size_t k = 0; k < kMaxLabel; k++) name += utf8_of(c);
        names.push_back(name);
    }
    for (const char* n : {"Space", "Left Shift", "Return", "Backspace", "Tab", "CapsLock"}) names.push_back(n);
    std::map<uint16_t, std::pair<uint32_t, uint32_t>> most;  // gid -> contours, points
    for (const std::string& name : names)
        for (auto& [gid, g] : run(name)) {
            auto [c, p] = counts(g.data);
            most[gid].first = std::max(most[gid].first, c);
            most[gid].second = std::max(most[gid].second, p);
            add_box(g.data);
        }
    for (auto& [gid, cp] : most) {
        auto [c, p] = cp;
        size_t& slot = s.slots[gid];
        slot = std::max({slot, pad4(12 + 2 * size_t(c) + 5 * size_t(p)), pad4(ext.glyph(gid).size())});
        s.points = uint16_t(std::max<uint32_t>(s.points, p));
        s.contours = uint16_t(std::max<uint32_t>(s.contours, c));
    }
    if (s.slots.empty()) return fail("ParkExt has none of the button glyphs");
    return l;
}

std::string icon_font(const IconLayout& l, const std::string& style, const std::string& face_layout,
                      const KeyNames* keys, std::string* error) {
    auto fail = [&](const std::string& e) {
        if (error) *error = e;
        return std::string();
    };
    if (style != "keyboard" && !kFaceLabels.count(style)) return fail("unknown style " + style);
    if (face_layout != "console" && face_layout != "xbox") return fail("unknown layout " + face_layout);
    if (style == "keyboard" && !keys) return fail("the keyboard icons need the keys");
    std::string ttf = rebuild(l.ext, draw_style(l.ext, *l.labels, style, face_layout, keys), l.shared);
    if (ttf.empty()) return fail("a " + style + " icon does not fit its slot");
    return ttf;
}

// The game loads its fonts into a heap with little room to spare: a ParkExt of the shared layout's size (every icon
// slot at its worst case) leaves the archive unloaded (2026-12: the game's own archive with ParkExt padded to that size
// fails the same way), one of the game's own size loads.
std::string icon_base(const IconLayout& l, std::string* error) {
    std::string ttf = rebuild(l.ext, {}, l.shared, true);
    if (ttf.size() > l.game_size) {
        if (error) *error = "the base font is larger than the game's (" + std::to_string(ttf.size()) + " bytes, not " +
                            std::to_string(l.game_size) + ")";
        return {};
    }
    return ttf;
}

std::string icon_archive(const IconLayout& l, const std::string& ttf) {
    return ttf.empty() ? std::string() : nookkit::replace_in_archive(l.sarc_zs, kExtFont, bfttf_encode(ttf, l.key));
}

}  // namespace nx
