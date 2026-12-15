// Reading zip files (saves.cpp: save imports; mod_manager.cpp: mod imports, also in the launcher). Header-only, so the
// launcher needs nothing of the runtime. No zip64: neither a save nor a mod needs it. Deflate needs NX_HAVE_ZLIB.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "save_storage.h"

#if defined(NX_HAVE_ZLIB)
#include <zlib.h>
#endif

namespace nx::zip {

inline bool fail(std::string* error, const std::string& why) {
    if (error) *error = why;
    return false;
}

inline uint16_t rd16(const unsigned char* p) { return uint16_t(p[0] | p[1] << 8); }
inline uint32_t rd32(const unsigned char* p) { return uint32_t(p[0] | p[1] << 8 | p[2] << 16) | uint32_t(p[3]) << 24; }

inline uint32_t crc32(const std::string& data) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char b : data) c = table[(c ^ b) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

inline bool read_at(std::ifstream& f, uint64_t off, size_t size, std::string& out) {
    out.resize(size);
    f.clear();
    f.seekg(std::streamoff(off));
    if (size) f.read(out.data(), std::streamsize(size));
    return bool(f);
}

struct Entry {
    std::string name;  // '/' separated, checked: relative, no ".."
    uint16_t flags = 0, method = 0;
    uint32_t crc = 0, csize = 0, usize = 0, offset = 0;
};

// Rejects what could write outside the destination: absolute paths, drive letters, "..".
inline bool safe_name(std::string& n) {
    std::replace(n.begin(), n.end(), '\\', '/');
    if (n.empty() || n[0] == '/' || n.find(':') != std::string::npos) return false;
    size_t pos = 0;
    while (pos <= n.size()) {
        size_t slash = n.find('/', pos);
        if (slash == std::string::npos) slash = n.size();
        if (slash - pos == 2 && n.compare(pos, 2, "..") == 0) return false;
        pos = slash + 1;
    }
    return true;
}

// The central directory. Directory entries and macOS's __MACOSX/ are left out.
inline bool list(const std::filesystem::path& zip, std::vector<Entry>& out, std::string* error) {
    std::ifstream f(zip, std::ios::binary);
    if (!f) return fail(error, "cannot open " + save_storage::path_utf8(zip));
    f.seekg(0, std::ios::end);
    const uint64_t size = uint64_t(f.tellg());
    if (size < 22) return fail(error, "not a zip file");
    const size_t tail = size_t(std::min<uint64_t>(size, 22 + 0xFFFF));
    std::string buf;
    if (!read_at(f, size - tail, tail, buf)) return fail(error, "cannot read the zip file");
    const auto* b = reinterpret_cast<const unsigned char*>(buf.data());
    size_t eocd = std::string::npos;
    for (size_t i = tail - 22 + 1; i-- > 0;)
        if (rd32(b + i) == 0x06054b50) {
            eocd = i;
            break;
        }
    if (eocd == std::string::npos) return fail(error, "not a zip file");
    const uint16_t count = rd16(b + eocd + 10);
    const uint32_t cd_size = rd32(b + eocd + 12), cd_off = rd32(b + eocd + 16);
    if (count == 0xFFFF || cd_size == 0xFFFFFFFF || cd_off == 0xFFFFFFFF) return fail(error, "zip64 not supported");
    if (uint64_t(cd_off) + cd_size > size) return fail(error, "damaged zip file");
    std::string cd;
    if (!read_at(f, cd_off, cd_size, cd)) return fail(error, "cannot read the zip file");
    const auto* c = reinterpret_cast<const unsigned char*>(cd.data());
    size_t pos = 0;
    for (uint16_t i = 0; i < count; ++i) {
        if (pos + 46 > cd.size() || rd32(c + pos) != 0x02014b50) return fail(error, "damaged zip file");
        Entry e;
        e.flags = rd16(c + pos + 8);
        e.method = rd16(c + pos + 10);
        e.crc = rd32(c + pos + 16);
        e.csize = rd32(c + pos + 20);
        e.usize = rd32(c + pos + 24);
        const size_t nlen = rd16(c + pos + 28), xlen = rd16(c + pos + 30), clen = rd16(c + pos + 32);
        e.offset = rd32(c + pos + 42);
        if (pos + 46 + nlen + xlen + clen > cd.size()) return fail(error, "damaged zip file");
        e.name.assign(cd, pos + 46, nlen);
        pos += 46 + nlen + xlen + clen;
        if (!safe_name(e.name)) return fail(error, "unsafe path in zip: " + e.name);
        if (e.name.back() == '/' || e.name.rfind("__MACOSX/", 0) == 0) continue;
        out.push_back(std::move(e));
    }
    return true;
}

inline bool inflate_raw(const std::string& in, std::string& out, std::string* error) {
#if defined(NX_HAVE_ZLIB)
    z_stream z{};
    if (inflateInit2(&z, -MAX_WBITS) != Z_OK) return fail(error, "zlib failed");
    z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(in.data()));
    z.avail_in = uInt(in.size());
    z.next_out = reinterpret_cast<Bytef*>(out.data());
    z.avail_out = uInt(out.size());
    const int r = inflate(&z, Z_FINISH);
    const bool ok = r == Z_STREAM_END && z.total_out == out.size();
    inflateEnd(&z);
    return ok || fail(error, "damaged zip file (inflate)");
#else
    (void)in, (void)out;
    return fail(error, "deflated zip needs zlib; use an uncompressed zip or a folder");
#endif
}

// One entry's bytes, checked against its CRC. `total` adds up what was read: more than `max` bytes is refused.
inline bool read(std::ifstream& f, const Entry& e, uint64_t& total, uint64_t max, std::string& plain,
                 std::string* error) {
    if (e.flags & 1) return fail(error, "encrypted zip entries are not supported");
    if (e.method != 0 && e.method != 8) return fail(error, "unsupported zip compression in " + e.name);
    total += e.usize;
    if (total > max) return fail(error, "zip too large");
    std::string head, data;
    if (!read_at(f, e.offset, 30, head) || rd32(reinterpret_cast<const unsigned char*>(head.data())) != 0x04034b50)
        return fail(error, "damaged zip file");
    const auto* h = reinterpret_cast<const unsigned char*>(head.data());
    const uint64_t at = uint64_t(e.offset) + 30 + rd16(h + 26) + rd16(h + 28);
    if (!read_at(f, at, e.csize, data)) return fail(error, "damaged zip file");
    if (e.method == 0) {
        if (e.csize != e.usize) return fail(error, "damaged zip file");
        plain.swap(data);
    } else {
        plain.assign(e.usize, '\0');
        if (!inflate_raw(data, plain, error)) return false;
    }
    if (crc32(plain) != e.crc) return fail(error, "damaged zip file (CRC mismatch in " + e.name + ")");
    return true;
}

}  // namespace nx::zip
