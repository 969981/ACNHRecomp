// The game's NEX connection as it passes through nn::ssl (hle_ssl.cpp), read for one thing: the address of the island
// host this player joins, for the ping overlay (host_ping.h). The formats are Rustendo's server's (crates/nex:
// websocket.rs, lite.rs, rmc.rs, matchmaking.rs, secure.rs), which match ACNH captures:
//   - the game upgrades `GET /` with `Sec-WebSocket-Protocol: NEX`, then sends one PRUDP Lite packet per binary frame
//     (its frames masked, the server's not);
//   - a Lite DATA packet carries a piece of an RMC message, the last piece with fragment id 0;
//   - a visitor asks GetSessionURLs (MatchMaking 21, method 41) for the session it joined: the answer lists the host
//     station's URLs, the public one marked with `Pa=` (secure.rs register);
//   - a host creates its session (MatchmakeExtension 109, methods 6 and 38); leaving is EndParticipation (50, 1) or
//     UnregisterGathering (21, 2).
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace nx {

class NexWatch {
public:
    // on_host: the host's IPv4 address (host byte order) when this player joins a session, 0 when it hosts or leaves.
    explicit NexWatch(void (*on_host)(uint32_t)) : on_host_(on_host) {}
    void sent(const uint8_t* p, size_t n);      // plaintext the game wrote
    void received(const uint8_t* p, size_t n);  // plaintext the server sent
    void closed();

    // The address in a station URL list's public URL (`Pa=`, else the first `address=`), 0 if none is IPv4.
    static uint32_t host_of_urls(const std::vector<std::string>& urls);

private:
    struct Direction {
        bool header_done = false;
        std::vector<uint8_t> pending;    // bytes not yet a whole header or frame
        std::vector<uint8_t> message;    // continuation frames joined
        std::vector<uint8_t> fragments;  // Lite DATA payloads until the one with fragment id 0
    };
    void feed(Direction& d, const uint8_t* p, size_t n, bool from_game);
    void packet(Direction& d, const uint8_t* p, size_t n, bool from_game);
    void rmc(const uint8_t* p, size_t n, bool from_game);
    void set_host(uint32_t ip);

    void (*on_host_)(uint32_t);
    std::mutex mu_;  // the game may read on one thread while it writes on another
    bool decided_ = false, nex_ = false;
    uint32_t host_ = 0;
    std::map<uint32_t, uint32_t> calls_;  // the game's call id -> protocol << 16 | method, for the answers
    Direction out_, in_;
};

}  // namespace nx
