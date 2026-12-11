// discord_join.h. Discord limits a join secret and a party id to 128 characters each.
#include "discord_join.h"

#include <cstdint>
#include <cstdio>
#include <mutex>
#include <random>

#include "rustendo.h"

namespace nx::discord {

namespace {

constexpr size_t kMost = 127;

bool code_ok(std::string_view code) {
    if (code.size() != 5 || code == "XXXXX") return false;  // 'XXXXX': the gate is not open yet (games/acnh/online.cpp)
    for (char c : code)
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))) return false;
    return true;
}

bool party_ok(std::string_view p) {  // what party_id makes
    if (p.size() != 16) return false;
    for (char c : p)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

bool network_ok(std::string_view n) {
    // "nextendo": an older build's secret, read so that the join is refused as another network's
    if (n == "nextendo" || n == "rustendo") return true;
    if (n.substr(0, 9) != "rustendo@" || n.size() == 9) return false;
    for (char c : n.substr(9))
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' ||
              c == ':'))
            return false;
    return true;
}

}  // namespace

std::string join_network() {
    if (rustendo::mode() == rustendo::Mode::Local) return {};
    if (!rustendo::custom()) return "rustendo";
    std::string host = rustendo::api();  // http(s)://host[:port][/...]
    if (size_t scheme = host.find("://"); scheme != std::string::npos) host.erase(0, scheme + 3);
    if (size_t path = host.find('/'); path != std::string::npos) host.resize(path);
    return "rustendo@" + host;
}

std::string make_secret(const std::string& party, const std::string& network, const std::string& code) {
    return "ph1:" + party + ":" + network + ":" + code;
}

std::optional<Secret> parse_secret(std::string_view s) {
    if (s.size() > kMost || s.substr(0, 4) != "ph1:") return std::nullopt;
    const size_t first = s.find(':', 4), last = s.rfind(':');
    if (first == std::string_view::npos || last <= first) return std::nullopt;
    Secret out{std::string(s.substr(4, first - 4)), std::string(s.substr(first + 1, last - first - 1)),
               std::string(s.substr(last + 1))};
    if (!party_ok(out.party) || !network_ok(out.network) || !code_ok(out.code)) return std::nullopt;
    return out;
}

// Random, kept while the code stays the same: anyone who sees the presence sees the id, and a hash of a Dodo Code
// (36^5 of them) could be reversed
std::string party_id(const std::string& network, const std::string& code) {
    static std::mutex lock;
    static std::string key, id;
    std::lock_guard lk(lock);
    if (key != network + ":" + code || id.empty()) {
        std::random_device rd;
        char hex[17];
        std::snprintf(hex, sizeof hex, "%08x%08x", unsigned(rd()), unsigned(rd()));
        key = network + ":" + code, id = hex;
    }
    return id;
}

// privacy 1 is stored by Discord as the JOIN, PARTY_PRIVACY_FRIENDS and PARTY_PRIVACY_VOICE_CHANNEL flags (194, read
// back from SET_ACTIVITY's reply), 0 as JOIN alone. supported_platforms: where Discord shows the join buttons (Social
// SDK, SetSupportedPlatforms); only the desktop game can join.
std::string party_json(const OnlineHost& h, const std::string& privacy, const std::string& network) {
    if ((privacy != "invite" && privacy != "public") || !h.hosting || h.gate != 4 || !code_ok(h.code) ||
        !network_ok(network))
        return {};
    const std::string party = party_id(network, h.code), secret = make_secret(party, network, h.code);
    if (secret.size() > kMost) return {};
    return ",\"party\":{\"id\":\"" + party + "\",\"size\":[" + std::to_string(h.members) + "," +
           std::to_string(h.max) + "],\"privacy\":" + (privacy == "public" ? "1" : "0") + "},\"secrets\":{\"join\":\"" +
           secret + "\"},\"supported_platforms\":[\"desktop\"]";
}

std::string visitor_party_json(const OnlineHost& h, const Secret& joined) {
    if (!h.visiting || h.code != joined.code || !code_ok(h.code) || !party_ok(joined.party)) return {};
    return ",\"party\":{\"id\":\"" + joined.party + "\",\"size\":[" + std::to_string(h.members) + "," +
           std::to_string(h.max) + "]}";
}

// shortcut: a key is found by its quoted name followed by ':', also inside another string's text; Discord's events put
// no such text before the key read, change to a parser if one does
std::optional<std::string> json_string(std::string_view json, std::string_view key) {
    const std::string quoted = "\"" + std::string(key) + "\"";
    for (size_t at = json.find(quoted); at != std::string_view::npos; at = json.find(quoted, at + 1)) {
        size_t k = at + quoted.size();
        while (k < json.size() && (json[k] == ' ' || json[k] == '\t' || json[k] == '\n' || json[k] == '\r')) k++;
        if (k >= json.size() || json[k] != ':') continue;
        for (k++; k < json.size() && (json[k] == ' ' || json[k] == '\t' || json[k] == '\n' || json[k] == '\r');) k++;
        if (k >= json.size() || json[k] != '"') return std::nullopt;
        std::string out;
        for (k++; k < json.size(); k++) {
            char c = json[k];
            if (c == '"') return out;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (++k >= json.size()) break;
            switch (json[k]) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
                uint32_t u = 0;
                for (int d = 0; d < 4; d++) {
                    const char h = ++k < json.size() ? json[k] : 0;
                    const int v = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10
                                  : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
                    if (v < 0) return std::nullopt;
                    u = u << 4 | uint32_t(v);
                }
                if (u < 0x80) out += char(u);
                else if (u < 0x800) out += char(0xc0 | u >> 6), out += char(0x80 | (u & 0x3f));
                else out += char(0xe0 | u >> 12), out += char(0x80 | (u >> 6 & 0x3f)), out += char(0x80 | (u & 0x3f));
                break;
            }
            default: out += json[k];  // \" \\ \/
            }
        }
        return std::nullopt;  // not closed
    }
    return std::nullopt;
}

bool is_join_event(std::string_view frame) {
    return json_string(frame, "cmd") == "DISPATCH" && json_string(frame, "evt") == "ACTIVITY_JOIN";
}

JoinCheck check_join(std::string_view secret, const std::string& network, bool signed_in, bool hosting_or_visiting) {
    const std::optional<Secret> s = parse_secret(secret);
    if (!s) return JoinCheck::BadSecret;
    if (s->network != network) return JoinCheck::OtherNetwork;
    if (!signed_in) return JoinCheck::SignedOut;
    if (hosting_or_visiting) return JoinCheck::Busy;
    return JoinCheck::Ok;
}

}  // namespace nx::discord
