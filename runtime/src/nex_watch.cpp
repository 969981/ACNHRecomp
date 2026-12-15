// The island host's address from the game's NEX stream (nex_watch.h).
#include "nex_watch.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace nx {

namespace {

constexpr size_t kMaxHeader = 16 << 10;
constexpr size_t kMaxMessage = 1 << 20;  // lite.rs MAX_MESSAGE

constexpr uint32_t key(uint32_t protocol, uint32_t method) { return protocol << 16 | method; }
constexpr uint32_t kGetSessionUrls = key(21, 41), kUnregisterGathering = key(21, 2), kEndParticipation = key(50, 1);
constexpr uint32_t kCreateSession = key(109, 6), kCreateSessionWithParam = key(109, 38);

uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(uint8_t(c)));
    return s;
}

// "a.b.c.d" -> host byte order, 0 if it is not one.
uint32_t ipv4(const std::string& s) {
    uint32_t ip = 0;
    int parts = 0;
    size_t i = 0;
    while (parts < 4) {
        if (i >= s.size() || !std::isdigit(uint8_t(s[i]))) return 0;
        uint32_t v = 0;
        for (int digits = 0; i < s.size() && std::isdigit(uint8_t(s[i])); i++, digits++)
            if (digits == 3 || (v = v * 10 + uint32_t(s[i] - '0')) > 255) return 0;
        ip = ip << 8 | v;
        if (++parts < 4 && (i >= s.size() || s[i++] != '.')) return 0;
    }
    return i == s.size() ? ip : 0;
}

// A station URL's parameter ("prudp:/address=1.2.3.4;port=5;Pa=..."): names compare without case, "" if absent.
std::string url_param(const std::string& url, const char* name) {
    const size_t start = url.find(":/");
    const std::string want = lower(name);
    for (size_t i = start == std::string::npos ? 0 : start + 2; i < url.size();) {
        size_t end = url.find(';', i);
        if (end == std::string::npos) end = url.size();
        const std::string kv = url.substr(i, end - i);
        const size_t eq = kv.find('=');
        if (eq != std::string::npos && lower(kv.substr(0, eq)) == want) return kv.substr(eq + 1);
        i = end + 1;
    }
    return {};
}

}  // namespace

uint32_t NexWatch::host_of_urls(const std::vector<std::string>& urls) {
    for (const std::string& u : urls)
        if (!url_param(u, "Pa").empty()) {
            if (const uint32_t ip = ipv4(url_param(u, "Pa"))) return ip;
            if (const uint32_t ip = ipv4(url_param(u, "address"))) return ip;
        }
    for (const std::string& u : urls)
        if (const uint32_t ip = ipv4(url_param(u, "address"))) return ip;
    return 0;
}

void NexWatch::set_host(uint32_t ip) {
    if (ip == host_) return;
    host_ = ip;
    on_host_(ip);
}

void NexWatch::sent(const uint8_t* p, size_t n) {
    std::lock_guard lk(mu_);
    if (decided_ && !nex_) return;
    feed(out_, p, n, true);
}

void NexWatch::received(const uint8_t* p, size_t n) {
    std::lock_guard lk(mu_);
    if (nex_) feed(in_, p, n, false);
}

void NexWatch::closed() {
    std::lock_guard lk(mu_);
    if (nex_) set_host(0);
    nex_ = false, decided_ = true;
}

void NexWatch::feed(Direction& d, const uint8_t* p, size_t n, bool from_game) {
    d.pending.insert(d.pending.end(), p, p + n);
    if (!d.header_done) {
        static const uint8_t kEnd[] = {'\r', '\n', '\r', '\n'};
        const auto end = std::search(d.pending.begin(), d.pending.end(), kEnd, kEnd + 4);
        if (end == d.pending.end()) {
            if (d.pending.size() > kMaxHeader) nex_ = false, decided_ = true, d.pending.clear();
            return;
        }
        if (from_game && !decided_) {  // the upgrade request says whether this is NEX at all
            const std::string head = lower(std::string(d.pending.begin(), end));
            const size_t proto = head.find("\nsec-websocket-protocol:");
            const size_t line_end = proto == std::string::npos ? proto : head.find('\n', proto + 1);
            nex_ = head.rfind("get ", 0) == 0 && proto != std::string::npos &&
                   head.substr(proto, line_end - proto).find("nex") != std::string::npos;
            decided_ = true;
            if (!nex_) return d.pending.clear();
        }
        d.pending.erase(d.pending.begin(), end + 4);
        d.header_done = true;
    }
    // WebSocket frames (RFC 6455): one Lite packet per binary message.
    for (;;) {
        const uint8_t* f = d.pending.data();
        const size_t have = d.pending.size();
        if (have < 2) return;
        const bool fin = f[0] & 0x80, masked = f[1] & 0x80;
        const uint8_t op = f[0] & 0x0F;
        size_t at = 2;
        uint64_t len = f[1] & 0x7F;
        if (len == 126) {
            if (have < 4) return;
            len = uint64_t(f[2]) << 8 | f[3], at = 4;
        } else if (len == 127) {
            if (have < 10) return;
            len = 0;
            for (int i = 0; i < 8; i++) len = len << 8 | f[2 + i];
            at = 10;
        }
        if (len > kMaxMessage) return void(nex_ = false);  // not a stream this can follow: stop watching
        const uint8_t* mask = f + at;
        if (masked) at += 4;
        if (have < at + len) return;
        if (op == 0 || op == 2) {
            const size_t from = d.message.size();
            d.message.insert(d.message.end(), f + at, f + at + len);
            if (masked)
                for (size_t i = 0; i < len; i++) d.message[from + i] ^= mask[i & 3];
            if (d.message.size() > kMaxMessage) return void(nex_ = false);
            if (fin) {
                packet(d, d.message.data(), d.message.size(), from_game);
                d.message.clear();
            }
        }
        d.pending.erase(d.pending.begin(), d.pending.begin() + ptrdiff_t(at + len));
        if (!nex_) return;
    }
}

// PRUDP Lite (lite.rs): 0x80 | options len | u16 payload len | stream types | src | dst | fragment id
// | u16 type | flags << 4 | u16 sequence | options | payload, little endian.
void NexWatch::packet(Direction& d, const uint8_t* p, size_t n, bool from_game) {
    while (n >= 12 && p[0] == 0x80) {
        const size_t options = p[1], size = le16(p + 2), whole = 12 + options + size;
        if (whole > n) return;
        const uint8_t fragment = p[7];
        const uint16_t type_flags = le16(p + 8);
        const bool data = (type_flags & 0xF) == 2, ack = (type_flags >> 4) & 1;
        if (data && !ack && size) {
            d.fragments.insert(d.fragments.end(), p + 12 + options, p + whole);
            if (d.fragments.size() > kMaxMessage) return void(nex_ = false);
            if (fragment == 0) {
                rmc(d.fragments.data(), d.fragments.size(), from_game);
                d.fragments.clear();
            }
        }
        p += whole, n -= whole;
    }
}

// RMC (rmc.rs). Request: u32 size | u8 protocol | 0x80 [u16 protocol if 0x7F] | u32 call | u32 method | params.
// Answer: u32 size | u8 protocol [u16] | u8 1 | u32 call | u32 method | 0x8000 | body; u8 0 | u32 error | u32 call.
void NexWatch::rmc(const uint8_t* p, size_t n, bool from_game) {
    if (n < 5 || le32(p) != n - 4) return;
    const uint8_t* const end = p + n;
    p += 4;
    const bool request = *p & 0x80;
    uint32_t protocol = *p++ & 0x7F;
    if (protocol == 0x7F) {
        if (end - p < 2) return;
        protocol = le16(p), p += 2;
    }
    if (request) {
        if (!from_game || end - p < 8) return;  // the server's requests are notifications
        const uint32_t call = le32(p), k = key(protocol, le32(p + 4));
        if (calls_.size() > 256) calls_.clear();  // answers that never came
        calls_[call] = k;
        if (k == kCreateSession || k == kCreateSessionWithParam || k == kEndParticipation || k == kUnregisterGathering)
            set_host(0);  // this player hosts, or the session ends
        return;
    }
    if (from_game || end - p < 9 || *p++ != 1) return;
    const auto it = calls_.find(le32(p));
    if (it == calls_.end()) return;
    const uint32_t k = it->second;
    calls_.erase(it);
    p += 8;
    if (k != kGetSessionUrls || end - p < 4) return;
    // list<string>: u32 count, then u16 length (with the closing 0) and the bytes for each (stream.rs)
    uint32_t count = le32(p);
    p += 4;
    std::vector<std::string> urls;
    for (; count && end - p >= 2; count--) {
        const size_t len = le16(p);
        p += 2;
        if (size_t(end - p) < len) return;
        std::string s(reinterpret_cast<const char*>(p), len);
        if (!s.empty() && s.back() == '\0') s.pop_back();
        urls.push_back(std::move(s));
        p += len;
    }
    if (const uint32_t ip = host_of_urls(urls)) set_host(ip);
}

}  // namespace nx
