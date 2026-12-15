// Discord join (runtime/src/discord_join.cpp): the secret carries the party, the online network and the Dodo Code and is
// read back strictly; a party is published only while the gate is open to anyone with the code and joining is allowed,
// and by a player who joined through it while they visit that island.
#include <cstdio>
#include <string>

#include "discord_join.h"
#include "rustendo.h"

namespace nx {
static rustendo::Mode g_mode = rustendo::Mode::Rustendo;
static bool g_custom = false;
rustendo::Mode rustendo::mode() { return g_mode; }
bool rustendo::custom() { return g_custom; }
std::string rustendo::api() { return g_custom ? "http://127.0.0.1:8090/" : "https://rustendo.network"; }
}  // namespace nx

using namespace nx;

static int failures = 0;
#define P "0123456789abcdef"  // a party id, as party_id makes them
#define CHECK(c) ((c) ? void() : void((std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c), failures++)))

static OnlineHost hosting(const char* code = "4BYHL", int gate = 4) {
    OnlineHost h;
    h.hosting = true, h.gate = gate, h.members = 2, h.max = 8, h.code = code;
    return h;
}

static void secret_round_trip() {
    for (const char* network : {"nextendo", "rustendo", "rustendo@127.0.0.1:8090"}) {
        const auto s = discord::parse_secret(discord::make_secret(P, network, "4BYHL"));
        CHECK(s && s->party == P && s->network == network && s->code == "4BYHL");
    }
}

static void secret_rejects() {
    CHECK(!discord::parse_secret("ph2:" P ":rustendo:4BYHL"));
    CHECK(!discord::parse_secret("ph1:rustendo:4BYHL"));  // no party
    CHECK(!discord::parse_secret("ph1:0123456789abcde:rustendo:4BYHL"));
    CHECK(!discord::parse_secret("ph1:0123456789ABCDEF:rustendo:4BYHL"));
    CHECK(!discord::parse_secret("ph1:" P ":4BYHL"));
    CHECK(!discord::parse_secret("ph1:" P ":rustendo:4byhl"));
    CHECK(!discord::parse_secret("ph1:" P ":rustendo:4BYH"));
    CHECK(!discord::parse_secret("ph1:" P ":rustendo:4BYHLX"));
    CHECK(!discord::parse_secret("ph1:" P ":dodo:4BYHL"));
    CHECK(!discord::parse_secret("ph1:" P ":rustendo@:4BYHL"));
    CHECK(!discord::parse_secret("ph1:" P ":rustendo@a b:4BYHL"));
    CHECK(!discord::parse_secret("ph1:" P ":rustendo@" + std::string(110, 'a') + ":4BYHL"));
    CHECK(!discord::parse_secret(""));
}

static void join_network_by_mode() {
    g_mode = rustendo::Mode::Local;
    CHECK(discord::join_network().empty());
    g_mode = rustendo::Mode::Rustendo, g_custom = false;
    CHECK(discord::join_network() == "rustendo");
    g_custom = true;
    CHECK(discord::join_network() == "rustendo@custom");  // the custom server's address stays out of the secret
    const std::string party = discord::party_json(hosting(), "public", discord::join_network());
    CHECK(!party.empty() && party.find("127.0.0.1") == std::string::npos && party.find("8090") == std::string::npos);
    g_custom = false;
}

static void party_private_empty() { CHECK(discord::party_json(hosting(), "private", "rustendo").empty()); }

static void party_needs_gate_4() { CHECK(discord::party_json(hosting("4BYHL", 5), "public", "rustendo").empty()); }

static void party_public() {
    const std::string j = discord::party_json(hosting(), "public", "rustendo");
    CHECK(j.find("\"size\":[2,8]") != std::string::npos);
    CHECK(j.find("\"privacy\":1") != std::string::npos);
    CHECK(j.find("\"supported_platforms\":[\"desktop\"]") != std::string::npos);  // where Discord shows Join
    const std::string id = discord::party_id("rustendo", "4BYHL");
    CHECK(j.find("\"join\":\"ph1:" + id + ":rustendo:4BYHL\"") != std::string::npos);
    CHECK(id.size() == 16 && id.find("4BYHL") == std::string::npos);
    CHECK(j.find("\"id\":\"" + id + "\"") != std::string::npos);
    CHECK(discord::party_id("rustendo", "4BYHM") != id);
}

// Anyone who sees the presence sees the party id: a hash of the code could be reversed (36^5 codes)
static void party_id_not_derived() {
    const std::string a = discord::party_id("rustendo", "AAAAA");
    CHECK(discord::party_id("rustendo", "AAAAA") == a);
    discord::party_id("rustendo", "BBBBB");
    CHECK(discord::party_id("rustendo", "AAAAA") != a);
}

static void party_invite() {
    const std::string j = discord::party_json(hosting(), "invite", "rustendo");
    CHECK(j.find("\"privacy\":0") != std::string::npos);
    CHECK(j.find("\"join\":\"ph1:" + discord::party_id("rustendo", "4BYHL") + ":rustendo:4BYHL\"") != std::string::npos);
}

static void party_not_hosting_empty() {
    OnlineHost h = hosting();
    h.hosting = false;
    CHECK(discord::party_json(h, "public", "rustendo").empty());
    CHECK(discord::party_json(hosting(), "public", "").empty());  // local play: no network to join through
}

static void party_code_placeholder_empty() {
    CHECK(discord::party_json(hosting("XXXXX"), "public", "rustendo").empty());
    CHECK(discord::party_json(hosting(""), "public", "rustendo").empty());
}

// Who joined through Discord shows the host's party while on that island: Discord puts them on the same card
static void visitor_party() {
    OnlineHost h;
    h.visiting = true, h.members = 3, h.max = 8, h.code = "4BYHL";
    const discord::Secret joined{P, "rustendo", "4BYHL"};
    const std::string j = discord::visitor_party_json(h, joined);
    CHECK(j == ",\"party\":{\"id\":\"" P "\",\"size\":[3,8]}");
    h.code = "4BYHM";  // another island
    CHECK(discord::visitor_party_json(h, joined).empty());
    h.code = "4BYHL", h.visiting = false;
    CHECK(discord::visitor_party_json(h, joined).empty());
}

static void json_string_basic() {
    const char* j = R"({"cmd":"DISPATCH","data":{"secret":"ph1:)" P R"(:rustendo:4BYHL"},"evt":"ACTIVITY_JOIN"})";
    CHECK(discord::json_string(j, "secret") == "ph1:" P ":rustendo:4BYHL");
    CHECK(discord::json_string(j, "evt") == "ACTIVITY_JOIN");
    CHECK(!discord::json_string(j, "nonce"));
    CHECK(!discord::json_string(R"({"secret":12})", "secret"));
    CHECK(!discord::json_string(R"({"secret":"open)", "secret"));
}

static void json_string_escapes() {
    CHECK(discord::json_string(R"({"k" : "a\"b\\c\u0041"})", "k") == "a\"b\\cA");
    CHECK(!discord::json_string(R"({"k":"\uZZZZ"})", "k"));
    CHECK(!discord::json_string(R"({"k":"\u00"})", "k"));
}

static void join_check_ok() {
    CHECK(discord::check_join("ph1:" P ":rustendo:4BYHL", "rustendo", true, false) == discord::JoinCheck::Ok);
}

static void join_check_mismatch() {
    CHECK(discord::check_join("ph1:" P ":rustendo:4BYHL", "nextendo", true, false) == discord::JoinCheck::OtherNetwork);
    CHECK(discord::check_join("ph1:" P ":rustendo@a.example:4BYHL", "rustendo@b.example", true, false) ==
          discord::JoinCheck::OtherNetwork);
    CHECK(discord::check_join("ph1:" P ":rustendo:4BYHL", "", true, false) == discord::JoinCheck::OtherNetwork);
    CHECK(discord::check_join("ph1:" P ":rustendo:4byhl", "rustendo", true, false) == discord::JoinCheck::BadSecret);
}

static void join_check_signed_out() {
    CHECK(discord::check_join("ph1:" P ":rustendo:4BYHL", "rustendo", false, false) == discord::JoinCheck::SignedOut);
}

static void join_refused_while_hosting() {
    CHECK(discord::check_join("ph1:" P ":rustendo:4BYHL", "rustendo", true, true) == discord::JoinCheck::Busy);
}

static void join_event_only_dispatch() {
    CHECK(discord::is_join_event(R"({"cmd":"DISPATCH","data":{"secret":"ph1:)" P R"(:rustendo:4BYHL"},"evt":"ACTIVITY_JOIN"})"));
    CHECK(!discord::is_join_event(R"({"cmd":"SUBSCRIBE","data":{"evt":"ACTIVITY_JOIN"},"evt":null,"nonce":"2"})"));
    CHECK(!discord::is_join_event(R"({"cmd":"DISPATCH","data":{},"evt":"READY"})"));
}

int main() {
    party_id_not_derived();
    join_event_only_dispatch();
    json_string_basic();
    json_string_escapes();
    join_check_ok();
    join_check_mismatch();
    join_check_signed_out();
    join_refused_while_hosting();
    secret_round_trip();
    secret_rejects();
    join_network_by_mode();
    party_private_empty();
    party_needs_gate_4();
    party_public();
    party_invite();
    party_not_hosting_empty();
    party_code_placeholder_empty();
    visitor_party();
    if (!failures) std::printf("discord_join: ok\n");
    return failures != 0;
}
