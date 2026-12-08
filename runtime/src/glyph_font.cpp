// glyph_font.h. The port of tools/make_button_glyphs.py's build(): the same code points get the same shapes (sizes,
// cut-outs and labels from the game's label font), and the script says where they come from. Two differences that do
// not change what is drawn: cubic curves become quadratic ones split until they are within one font unit
// (fontTools' Cu2QuPen, max_err 1.0, finds fewer points), and loca is written in its long format.
#include "glyph_font.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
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

// The font with some glyphs replaced (gid -> encoded glyph): glyf and loca (long) rebuilt, head's box and maxp's
// point and contour counts made to fit, DSIG (a signature over the old tables) dropped, checksums made again.
std::string rebuild(Ttf f, const std::map<uint32_t, std::string>& replaced) {
    std::string glyf, loca;
    int16_t box[4] = {INT16_MAX, INT16_MAX, INT16_MIN, INT16_MIN};
    for (uint32_t gid = 0; gid < f.glyphs; gid++) {
        auto it = replaced.find(gid);
        std::string g = it != replaced.end() ? it->second : f.glyph(gid);
        g.resize((g.size() + 3) / 4 * 4, '\0');
        loca.append(4, '\0');
        put32(loca, loca.size() - 4, uint32_t(glyf.size()));
        if (g.size() >= 10 && sbe16(g, 0) != 0)
            for (int k = 0; k < 4; k++)
                box[k] = k < 2 ? std::min(box[k], sbe16(g, 2 + 2 * k)) : std::max(box[k], sbe16(g, 2 + 2 * k));
        glyf += g;
    }
    loca.append(4, '\0');
    put32(loca, loca.size() - 4, uint32_t(glyf.size()));
    f.tables["glyf"] = glyf;
    f.tables["loca"] = loca;
    f.tables.erase("DSIG");

    std::string& head = f.tables["head"];
    put32(head, 8, 0);  // checkSumAdjustment, set below
    if (box[0] <= box[2])
        for (int k = 0; k < 4; k++) put16(head, 36 + 2 * k, uint16_t(box[k]));
    put16(head, 50, 1);
    std::string& maxp = f.tables["maxp"];
    if (be32(maxp, 0) == 0x00010000 && maxp.size() >= 10)
        for (auto& [gid, g] : replaced) {
            size_t contours = be16(g, 0), points = contours ? be16(g, 10 + 2 * (contours - 1)) + 1 : 0;
            put16(maxp, 6, std::max<uint32_t>(be16(maxp, 6), uint32_t(points)));
            put16(maxp, 8, std::max<uint32_t>(be16(maxp, 8), uint32_t(contours)));
        }

    size_t n = f.tables.size(), pow2 = 1, log2 = 0;
    while (pow2 * 2 <= n) pow2 *= 2, log2++;
    std::string out(12 + 16 * n, '\0');
    put32(out, 0, f.version);
    put16(out, 4, uint32_t(n));
    put16(out, 6, uint32_t(16 * pow2));
    put16(out, 8, uint32_t(log2));
    put16(out, 10, uint32_t(16 * n - 16 * pow2));
    size_t k = 0, head_at = 0;
    for (auto& [tag, data] : f.tables) {
        size_t r = 12 + 16 * k++;
        out.replace(r, 4, tag);
        put32(out, r + 4, checksum(data));
        put32(out, r + 8, uint32_t(out.size()));
        put32(out, r + 12, uint32_t(data.size()));
        if (tag == "head") head_at = out.size();
        out += data;
        out.resize((out.size() + 3) / 4 * 4, '\0');
    }
    put32(out, head_at + 8, 0xB1B0AFBA - checksum(out));
    return out;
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

    double width(const std::string& s, double cap_h) const {
        double w = 0;
        for (char c : s) w += font.advance(font.gid_of(uint8_t(c)));
        return cap_h / cap * (w - 0.04 * cap * double(s.size() - 1));
    }

    bool draw(Pen& pen, const std::string& s, double cx, double cy, double cap_h, bool hole) const {
        double k = cap_h / cap, x = -width(s, cap_h) / (2 * k);
        for (char c : s) {
            uint16_t gid = font.gid_of(uint8_t(c));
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

// Menu/View (Xbox), Options/Create (PlayStation): in a disc ("disc"), a ring ("ring") or alone ("bare").
Outline system_button(const Box& b, const std::string& kind, const std::string& frame) {
    double cx = (b.x0 + b.x1) / 2, cy = (b.y0 + b.y1) / 2, r = std::min(b.x1 - b.x0, b.y1 - b.y0) / 2;
    Pen pen;
    if (frame == "disc") {
        pen.circle(cx, cy, r);
    } else if (frame == "ring") {
        pen.circle(cx, cy, r);
        pen.circle(cx, cy, 0.83 * r, true);
    } else {
        r *= 1.25;  // alone, the symbol takes the whole box
    }
    bool cut = frame == "disc";
    double s = 0.5 * r;  // the symbol's half size
    // the upright pill of Options and Create: ink alone, else cut from the disc or drawn in the ring
    auto pill = [&] {
        if (frame == "bare") {
            pen.rrect(cx - 0.82 * s, cy - 1.25 * s, cx + 0.82 * s, cy + 1.25 * s, 0.82 * s);
            cut = true;
        } else {
            pen.rrect(cx - 0.82 * s, cy - 1.25 * s, cx + 0.82 * s, cy + 1.25 * s, 0.82 * s, cut);
            cut = !cut;
        }
    };
    if (kind == "menu" || kind == "options") {
        // three bars; Options' are shorter and sit in a narrow upright pill, as on the pad
        double half = kind == "menu" ? s : 0.62 * s, th = 0.13 * r;
        if (kind == "options") pill();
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
    } else if (kind == "create") {
        // an upright pill with an arrow pointing up out of a tray (share)
        pill();
        double t = 0.12 * r;
        pen.poly({{cx, cy + 0.85 * s}, {cx + 0.5 * s, cy + 0.3 * s}, {cx + t / 2, cy + 0.3 * s},
                  {cx + t / 2, cy - 0.45 * s}, {cx - t / 2, cy - 0.45 * s}, {cx - t / 2, cy + 0.3 * s},
                  {cx - 0.5 * s, cy + 0.3 * s}},
                 cut);
        pen.rrect(cx - 0.5 * s, cy - 0.85 * s, cx + 0.5 * s, cy - 0.85 * s + t, t / 2, cut);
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
    {"playstation", {{"south", "cross"}, {"east", "circle"}, {"west", "square"}, {"north", "triangle"}}}};
const std::map<std::string, std::map<std::string, std::string>> kOtherLabels = {
    {"xbox", {{"L", "LB"}, {"R", "RB"}, {"ZL", "LT"}, {"ZR", "RT"}, {"plus", "menu"}, {"minus", "view"}}},
    {"playstation", {{"L", "L1"}, {"R", "R1"}, {"ZL", "L2"}, {"ZR", "R2"}, {"plus", "options"}, {"minus", "create"}}}};

// ParkExt code points by the game button they show: the solid set (E0Ex) and the outlined one (E0Ax).
const std::map<std::string, std::pair<uint32_t, uint32_t>> kFace = {
    {"A", {0xE0E0, 0xE0A0}}, {"B", {0xE0E1, 0xE0A1}}, {"X", {0xE0E2, 0xE0A2}}, {"Y", {0xE0E3, 0xE0A3}}};
const std::map<std::string, std::pair<uint32_t, uint32_t>> kShoulder = {
    {"L", {0xE0E4, 0xE0A4}}, {"R", {0xE0E5, 0xE0A5}}, {"ZL", {0xE0E6, 0xE0A6}}, {"ZR", {0xE0E7, 0xE0A7}}};
// + and -: in a disc (filled, outlined) and bare (filled, outlined).
const std::map<std::string, std::vector<std::pair<uint32_t, const char*>>> kSystem = {
    {"plus", {{0xE0EF, "disc"}, {0xE0B3, "ring"}, {0xE0F1, "bare"}, {0xE0B5, "bare"}}},
    {"minus", {{0xE0F0, "disc"}, {0xE0B4, "ring"}, {0xE0F2, "bare"}, {0xE0B6, "bare"}}}};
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

// ParkExt (TTF) with the style's glyphs replaced; *count the glyphs replaced.
std::string build(const Ttf& ext, const Labels& labels, const std::string& style, const std::string& layout,
                  int* count) {
    std::map<uint32_t, std::string> replaced;
    Ttf out = ext;
    std::string& hmtx = out.tables["hmtx"];
    // The glyph of cp becomes `glyph` (the advance stays; the left side bearing is the new outline's).
    auto put = [&](uint32_t cp, std::string glyph, int lsb) {
        uint16_t gid = ext.gid_of(cp);
        if (!gid) return;  // not in this font version: nothing to replace
        put16(hmtx, ext.lsb_at(gid), uint16_t(lsb));
        replaced[gid] = std::move(glyph);
    };
    auto box_of = [&](uint32_t cp, Box& b) {
        std::string g = ext.glyph(ext.gid_of(cp));
        if (g.size() < 10) return false;
        b = {double(sbe16(g, 2)), double(sbe16(g, 4)), double(sbe16(g, 6)), double(sbe16(g, 8))};
        return true;
    };
    auto draw = [&](uint32_t cp, uint32_t box_cp, auto&& paint) {
        Box b;
        if (!ext.gid_of(cp) || !box_of(box_cp, b)) return;
        std::array<int, 4> bounds;
        std::string g = encode(paint(b), &bounds);
        put(cp, std::move(g), bounds[0]);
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
                if (uint16_t gid = ext.gid_of(from))
                    put(to, ext.glyph(gid), sbe16(ext.tables.at("hmtx"), ext.lsb_at(gid)));
            };
            copy(cps.first, kFace.at(src).first);
            copy(cps.second, kFace.at(src).second);
        }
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
                draw(entry.first, frame == "bare" ? 0xE0F1 : entry.first,
                     [&](const Box& b) { return system_button(b, kind, frame); });
            }
        }
        for (const DpadSpec& d : kDpad)
            draw(d.cp, d.cp, [&](const Box& b) { return dpad(b, d.fill, d.lit, d.arrows); });
    }
    *count = int(replaced.size());
    return rebuild(std::move(out), replaced);
}

}  // namespace

std::string button_glyph_archive(const std::string& sarc_zs, const std::string& style, const std::string& layout,
                                 std::string* error) {
    auto fail = [&](const std::string& e) {
        if (error) *error = e;
        return std::string();
    };
    if (!kFaceLabels.count(style) || (layout != "console" && layout != "xbox")) return fail("unknown style or layout");
    std::string label_name;
    for (const std::string& n : nookkit::archive_files(sarc_zs))
        if (n.size() >= std::string(kLabelFontSuffix).size() &&
            n.compare(n.size() - std::string(kLabelFontSuffix).size(), std::string::npos, kLabelFontSuffix) == 0)
            label_name = n;
    std::string ext_b = nookkit::archive_file(sarc_zs, kExtFont), label_b = nookkit::archive_file(sarc_zs, label_name);
    if (ext_b.empty() || label_b.empty()) return fail("the archive has no ParkExt.bfttf or *P_Seurat-B.bfttf");
    std::string ext_ttf, label_ttf;
    uint32_t key = 0, label_key = 0;
    Ttf ext, label;
    if (!bfttf_decode(ext_b, ext_ttf, key) || !bfttf_decode(label_b, label_ttf, label_key) || !ext.parse(ext_ttf) ||
        !label.parse(label_ttf))
        return fail("its fonts are not TrueType fonts with glyf outlines");
    Labels labels(label);
    if (labels.cap <= 0) return fail("the label font has no H");
    int count = 0;
    std::string ttf = build(ext, labels, style, layout, &count);
    if (!count) return fail("ParkExt has none of the button glyphs");
    std::string out = nookkit::replace_in_archive(sarc_zs, kExtFont, bfttf_encode(ttf, key));
    if (out.empty()) return fail("the archive cannot be written");
    return out;
}

}  // namespace nx
