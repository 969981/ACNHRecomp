// nex_watch.cpp against a NEX stream built the way Rustendo's server reads and writes it (crates/nex websocket.rs,
// lite.rs, rmc.rs): the visitor's GetSessionURLs answer names the host, a session the player creates clears it, and
// a stream that is not NEX is left alone. Bytes arrive in any split, as the game's reads and writes do.
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "nex_watch.h"

static int g_failures = 0;
#define CHECK(x)                                                              \
    do {                                                                      \
        if (!(x)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            g_failures++;                                                     \
        }                                                                     \
    } while (0)

using Bytes = std::vector<uint8_t>;

static uint32_t g_host = 0xFFFFFFFF;  // nothing reported yet
static int g_reports = 0;
static void on_host(uint32_t ip) { g_host = ip, g_reports++; }

static void u16(Bytes& b, uint32_t v) { b.push_back(uint8_t(v)), b.push_back(uint8_t(v >> 8)); }
static void u32(Bytes& b, uint32_t v) { u16(b, v & 0xFFFF), u16(b, v >> 16); }
static void str(Bytes& b, const std::string& s) {
    u16(b, uint32_t(s.size() + 1));
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}

static Bytes rmc_request(uint16_t protocol, uint32_t call, uint32_t method, const Bytes& params) {
    Bytes body;
    if (protocol < 0x7F) body.push_back(uint8_t(protocol | 0x80));
    else body.push_back(0xFF), u16(body, protocol);
    u32(body, call), u32(body, method);
    body.insert(body.end(), params.begin(), params.end());
    Bytes out;
    u32(out, uint32_t(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

static Bytes rmc_answer(uint16_t protocol, uint32_t call, uint32_t method, const Bytes& result) {
    Bytes body;
    body.push_back(uint8_t(protocol)), body.push_back(1);
    u32(body, call), u32(body, method | 0x8000);
    body.insert(body.end(), result.begin(), result.end());
    Bytes out;
    u32(out, uint32_t(body.size()));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// Lite DATA packets carrying `message`, cut in pieces of `piece` bytes (the last with fragment id 0), plus an ACK.
static Bytes lite(const Bytes& message, size_t piece) {
    Bytes out = {0x80, 0, 0, 0, 0xAA, 0x0F, 0x01, 0, 0x12, 0, 0, 0};  // an ACK first (DATA | ACK << 4): no payload
    for (size_t at = 0, n = 0; at < message.size(); at += piece, n++) {
        const size_t len = std::min(piece, message.size() - at);
        const bool last = at + len == message.size();
        Bytes p = {0x80, 0};
        u16(p, uint32_t(len));
        p.insert(p.end(), {0xAA, 0x0F, 0x01, uint8_t(last ? 0 : n + 1)});
        u16(p, 2 | (0x002 | 0x004) << 4), u16(p, uint32_t(n));  // DATA, reliable, needs an ACK
        p.insert(p.end(), message.begin() + long(at), message.begin() + long(at + len));
        out.insert(out.end(), p.begin(), p.end());
    }
    return out;
}

// One binary WebSocket frame; the game's are masked.
static Bytes frame(const Bytes& data, bool masked) {
    Bytes f = {0x82};
    const uint8_t m = masked ? 0x80 : 0;
    if (data.size() < 126) {
        f.push_back(uint8_t(data.size()) | m);
    } else {
        f.push_back(126 | m), f.push_back(uint8_t(data.size() >> 8)), f.push_back(uint8_t(data.size()));
    }
    const uint8_t key[4] = {0x12, 0x34, 0x56, 0x78};
    if (masked) f.insert(f.end(), key, key + 4);
    for (size_t i = 0; i < data.size(); i++) f.push_back(uint8_t(masked ? data[i] ^ key[i & 3] : data[i]));
    return f;
}

static Bytes text(const char* s) { return Bytes(s, s + std::string(s).size()); }
static Bytes cat(Bytes a, const Bytes& b) { return a.insert(a.end(), b.begin(), b.end()), a; }

static void feed(nx::NexWatch& w, const Bytes& b, bool from_game, size_t step) {
    for (size_t at = 0; at < b.size(); at += step) {
        const size_t n = std::min(step, b.size() - at);
        if (from_game) w.sent(b.data() + at, n);
        else w.received(b.data() + at, n);
    }
}

int main() {
    const Bytes upgrade = text("GET / HTTP/1.1\r\nHost: g.example\r\nUpgrade: websocket\r\nSec-WebSocket-Key: NEX\r\n"
                               "Sec-WebSocket-Protocol: NEX\r\n\r\n");
    const Bytes switched = text("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                "Sec-WebSocket-Protocol: NEX\r\n\r\n");
    Bytes urls;
    u32(urls, 2);
    str(urls, "prudp:/address=192.168.4.165;port=2;Pl=3;Tpt=2;natf=0;natm=0;pmp=0;sid=30;upnp=0");
    str(urls, "prudp:/address=203.0.113.7;port=40123;PID=7;RVCID=1671;type=11;Pa=203.0.113.7");

    for (const size_t step : {size_t(1), size_t(7), size_t(4096)}) {
        g_host = 0xFFFFFFFF, g_reports = 0;
        nx::NexWatch w(on_host);
        Bytes gid;
        u32(gid, 1234);
        feed(w, cat(upgrade, frame(lite(rmc_request(21, 9, 41, gid), 5), true)), true, step);
        // another call's answer first: not the one asked for
        feed(w, cat(switched, frame(lite(rmc_answer(21, 8, 41, urls), 1000), false)), false, step);
        CHECK(g_reports == 0);
        feed(w, frame(lite(rmc_answer(21, 9, 41, urls), 9), false), false, step);
        CHECK(g_host == 0xCB007107u);  // 203.0.113.7: the public URL's, not the LAN one
        feed(w, frame(lite(rmc_request(109, 10, 38, Bytes(40, 0)), 1000), true), true, step);  // creates its own
        CHECK(g_host == 0 && g_reports == 2);
        feed(w, frame(lite(rmc_request(21, 11, 41, gid), 1000), true), true, step);
        feed(w, frame(lite(rmc_answer(21, 11, 41, urls), 1000), false), false, step);
        CHECK(g_host == 0xCB007107u);
        w.closed();
        CHECK(g_host == 0 && g_reports == 4);
    }

    // Not NEX (an island-service request): nothing is read or reported.
    {
        g_reports = 0;
        nx::NexWatch w(on_host);
        feed(w, text("GET /api/v1/lands HTTP/1.1\r\nHost: api.example\r\n\r\n"), true, 4096);
        feed(w, frame(lite(rmc_answer(21, 9, 41, urls), 1000), false), false, 4096);
        w.closed();
        CHECK(g_reports == 0);
    }

    CHECK(nx::NexWatch::host_of_urls({"prudp:/address=10.0.0.2;port=1"}) == 0x0A000002u);
    CHECK(nx::NexWatch::host_of_urls({"prudp:/address=host.example;port=1"}) == 0);
    CHECK(nx::NexWatch::host_of_urls({"prudp:/address=1.2.3.400;port=1", "prudp:/address=1.2.3.4"}) == 0x01020304u);

    std::printf(g_failures ? "nex_watch_test: %d failure(s)\n" : "nex_watch_test: ok\n", g_failures);
    return g_failures ? 1 : 0;
}
