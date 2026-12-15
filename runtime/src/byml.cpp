// BYML (byml.h): the writer from nookkit-formats/src/byml/document.rs, and a reader for the game's tables.
#include "byml.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>

namespace nx::byml {

namespace {

uint8_t byml_type(const Node& n) {
    switch (n.kind) {
        case Node::String: return 0xA0;
        case Node::Array: return 0xC0;
        case Node::Dict: return 0xC1;
        case Node::Bool: return 0xD0;
        case Node::Int: return 0xD1;
        case Node::Float: return 0xD2;
        case Node::Int64: return 0xD4;
        case Node::Null: return 0xFF;
    }
    return 0xFF;
}

struct Writer {
    std::string out;
    bool be = false;
    std::vector<std::string> keys, strings;

    void put(uint64_t v, int n) {
        for (int k = 0; k < n; k++) out += char(v >> (8 * (be ? n - 1 - k : k)));
    }
    void fill32(size_t at, uint32_t v) {
        for (int k = 0; k < 4; k++) out[at + size_t(k)] = char(v >> (8 * (be ? 3 - k : k)));
    }
    void align4() {
        while (out.size() % 4) out += '\0';
    }
    static uint32_t index(const std::vector<std::string>& t, const std::string& s) {
        return uint32_t(std::lower_bound(t.begin(), t.end(), s) - t.begin());
    }
    uint32_t table(const std::vector<std::string>& t) {
        if (t.empty()) return 0;
        uint32_t start = uint32_t(out.size());
        put(0xC2, 1), put(t.size(), 3);
        size_t at = 4 + (t.size() + 1) * 4;
        for (auto& s : t) put(at, 4), at += s.size() + 1;
        put(at, 4);
        for (auto& s : t) out += s, out += '\0';
        align4();
        return start;
    }
    bool value(const Node& n, uint32_t& v, int depth = 0) {
        if (depth > 256 || out.size() > 0xFFFFFFF0) return false;
        switch (n.kind) {
            case Node::String: v = index(strings, n.str); return true;
            case Node::Bool: v = n.num != 0; return true;
            case Node::Int: v = uint32_t(int32_t(n.num)); return true;
            case Node::Float: std::memcpy(&v, &n.f, 4); return true;
            case Node::Null: v = 0; return true;
            case Node::Int64: v = uint32_t(out.size()), put(uint64_t(n.num), 8); return true;
            case Node::Array: {
                if (n.arr.size() > 0xFFFFFF) return false;
                v = uint32_t(out.size());
                put(0xC0, 1), put(n.arr.size(), 3);
                for (auto& item : n.arr) put(byml_type(item), 1);
                align4();
                size_t slots = out.size();
                out.resize(out.size() + n.arr.size() * 4);
                for (size_t k = 0; k < n.arr.size(); k++) {
                    uint32_t item;
                    if (!value(n.arr[k], item, depth + 1)) return false;
                    fill32(slots + k * 4, item);
                }
                return true;
            }
            case Node::Dict: {
                if (n.dict.size() > 0xFFFFFF) return false;
                v = uint32_t(out.size());
                put(0xC1, 1), put(n.dict.size(), 3);
                std::vector<size_t> slots;
                for (auto& [key, item] : n.dict) {
                    put(index(keys, key), 3), put(byml_type(item), 1);
                    slots.push_back(out.size());
                    out.resize(out.size() + 4);
                }
                size_t k = 0;
                for (auto& [key, item] : n.dict) {
                    uint32_t x;
                    if (!value(item, x, depth + 1)) return false;
                    fill32(slots[k++], x);
                }
                return true;
            }
        }
        return false;
    }
};

bool collect_strings(const Node& n, std::set<std::string>& keys, std::set<std::string>& strings, int depth = 0) {
    if (depth > 256) return false;
    if (n.kind == Node::String) {
        if (n.str.find('\0') != std::string::npos) return false;
        strings.insert(n.str);
    }
    for (auto& item : n.arr)
        if (!collect_strings(item, keys, strings, depth + 1)) return false;
    for (auto& [key, item] : n.dict) {
        if (key.find('\0') != std::string::npos) return false;
        keys.insert(key);
        if (!collect_strings(item, keys, strings, depth + 1)) return false;
    }
    return true;
}

constexpr int kDeepest = 64;  // containers inside containers; the game's files go a few deep

struct Reader {
    std::string_view d;
    std::vector<std::string> keys, strings;
    std::string why;

    bool fail(const char* what, size_t at) {
        char b[96];
        std::snprintf(b, sizeof b, "%s at 0x%zx", what, at);
        why = b;
        return false;
    }
    bool has(size_t at, size_t n) const { return at <= d.size() && n <= d.size() - at; }
    uint32_t u32(size_t at) const {
        uint32_t v;
        std::memcpy(&v, d.data() + at, 4);
        return v;
    }
    uint32_t u24(size_t at) const { return uint8_t(d[at]) | uint8_t(d[at + 1]) << 8 | uint8_t(d[at + 2]) << 16; }

    bool table(uint32_t at, std::vector<std::string>& out) {
        if (!at) return true;
        if (!has(at, 4) || uint8_t(d[at]) != 0xc2) return fail("not a string table", at);
        const uint32_t n = u24(at + 1);
        if (!has(at + 4, (size_t(n) + 1) * 4)) return fail("string table past the end", at);
        for (uint32_t i = 0; i < n; i++) {
            const size_t from = size_t(at) + u32(at + 4 + 4 * i), to = d.find('\0', from);
            if (from >= d.size() || to == std::string_view::npos) return fail("string past the end", at);
            out.emplace_back(d.substr(from, to - from));
        }
        return true;
    }

    bool value(uint8_t type, uint32_t v, Node& out, int depth, size_t at) {
        switch (type) {
        case 0xa0:
            if (v >= strings.size()) return fail("string index out of the table", at);
            out.kind = Node::String, out.str = strings[v];
            return true;
        case 0xc0:
        case 0xc1: return node(v, out, depth + 1);
        case 0xd0: out.kind = Node::Bool, out.num = v != 0; return true;
        case 0xd1: out.kind = Node::Int, out.num = int32_t(v); return true;
        case 0xd2: out.kind = Node::Float, std::memcpy(&out.f, &v, 4); return true;
        case 0xff: out.kind = Node::Null; return true;
        default: return fail("a kind of value this does not read", at);
        }
    }

    bool node(uint32_t at, Node& out, int depth) {
        if (depth > kDeepest) return fail("containers nested too deep", at);
        if (!has(at, 4)) return fail("container past the end", at);
        const uint8_t type = uint8_t(d[at]);
        const uint32_t n = u24(at + 1);
        if (type == 0xc0) {
            const size_t values = size_t(at) + 4 + ((size_t(n) + 3) & ~size_t(3));
            if (!has(at + 4, n) || !has(values, size_t(n) * 4)) return fail("array past the end", at);
            out.kind = Node::Array;
            out.arr.resize(n);
            for (uint32_t i = 0; i < n; i++)
                if (!value(uint8_t(d[at + 4 + i]), u32(values + 4 * i), out.arr[i], depth, at)) return false;
            return true;
        }
        if (type != 0xc1) return fail("not a container", at);
        if (!has(at + 4, size_t(n) * 8)) return fail("hash past the end", at);
        out.kind = Node::Dict;
        for (uint32_t i = 0; i < n; i++) {
            const size_t e = size_t(at) + 4 + 8 * size_t(i);
            const uint32_t key = u24(e);
            if (key >= keys.size()) return fail("key index out of the table", e);
            if (!value(uint8_t(d[e + 3]), u32(e + 4), out.dict[keys[key]], depth, e)) return false;
        }
        return true;
    }
};

}  // namespace

std::string write(const Node& root, bool big_endian, uint16_t version) {
    if (root.kind != Node::Array && root.kind != Node::Dict && root.kind != Node::Null) return {};
    std::set<std::string> keys, strings;
    if (!collect_strings(root, keys, strings)) return {};
    Writer w;
    w.be = big_endian;
    w.keys.assign(keys.begin(), keys.end());
    w.strings.assign(strings.begin(), strings.end());
    w.out = big_endian ? "BY" : "YB";
    w.put(version, 2);
    w.out.resize(16);
    w.fill32(4, w.table(w.keys));
    w.fill32(8, w.table(w.strings));
    if (root.kind != Node::Null) {
        uint32_t at;
        if (!w.value(root, at)) return {};
        w.fill32(12, at);
    }
    return w.out;
}

bool parse(std::string_view file, Node& root, std::string* why) {
    Reader r{file};
    bool ok = false;
    if (!r.has(0, 16) || file.substr(0, 2) != "YB") r.fail("not a little-endian BYML file", 0);
    else if (uint16_t version = uint16_t(r.u32(0) >> 16); version < 2 || version > 4) r.fail("a BYML version other than 2-4", 2);
    else ok = r.table(r.u32(4), r.keys) && r.table(r.u32(8), r.strings) && r.node(r.u32(12), root = Node{}, 0);
    if (why) *why = ok ? std::string() : r.why;
    return ok;
}

}  // namespace nx::byml
