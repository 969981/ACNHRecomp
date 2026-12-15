// rustendo_client.cpp's account client against a loopback stand-in for a custom Rustendo server: id_token and
// baasUserID fetch, friend list parsing (Rustendo's fields) and the DNS redirect table. Needs curl on PATH, like the
// client itself.
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

#include "ldn_net.h"
#include "rustendo.h"

namespace nx {
void log(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
}
}  // namespace nx

using namespace nx;

static int g_failures = 0;
#define CHECK(x)                                                         \
    do {                                                                 \
        if (!(x)) {                                                      \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
            g_failures++;                                                \
        }                                                                \
    } while (0)

static const char* kIdToken = R"({"id_token":"eyJ.abc.def","expires_in":3600,"nickname":"Tester"})";
static const char* kMe = R"({"pid":1800000042,"username":"Tester","baas_id":"0123456789abcdef"})";
static const char* kFriends = R"({"friends":[
  {"pid":1800000001,"name":"Alpha","baas_id":"aaaaaaaaaaaaaaaa","favorite":true,
   "playing":"01006F8002326000","online_play":true},
  {"pid":1800000002,"name":"Be\"ta"},
  {"pid":1800000003,"username":"Gamma","baas_id":"bad","playing":"01006F8002326000","online_play":false}
],"incoming":[{"pid":1800000004,"name":"Delta","friend_code":"SW-4444-4444-4444"}],"outgoing":[]})";

static void serve(sock_t listener, std::atomic<bool>* stop) {
    while (!*stop) {
        if (!wait_socket(listener, false, 100)) continue;
        sock_t c = accept(listener, nullptr, nullptr);
        if (c == kBadSock) continue;
        std::string req;
        char buf[4096];
        while (req.find("\r\n\r\n") == std::string::npos) {
            int n = int(recv(c, buf, sizeof buf, 0));
            if (n <= 0) break;
            req.append(buf, size_t(n));
        }
        const bool authed = req.find("Authorization: Bearer access-1") != std::string::npos;
        std::string body = "{}";
        int status = 404;
        if (!authed) {
            status = 401;
        } else if (req.rfind("GET /api/game/id-token ", 0) == 0) {
            status = 200, body = kIdToken;
        } else if (req.rfind("GET /api/me ", 0) == 0) {
            status = 200, body = kMe;
        } else if (req.rfind("GET /api/friends ", 0) == 0) {
            status = 200, body = kFriends;
        }
        std::string resp = "HTTP/1.1 " + std::to_string(status) + " X\r\nContent-Type: application/json\r\n" +
                           "Content-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        send_all(c, resp.data(), resp.size());
        sock_close(c);
    }
}

int main() {
    net_init();
    sock_t l = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bind(l, reinterpret_cast<sockaddr*>(&a), sizeof a);
    socklen_t al = sizeof a;
    getsockname(l, reinterpret_cast<sockaddr*>(&a), &al);
    listen(l, 8);
    std::atomic<bool> stop{false};
    std::thread server(serve, l, &stop);

    const std::string base = "http://127.0.0.1:" + std::to_string(ntohs(a.sin_port));
#ifdef _WIN32
    _putenv_s("RUSTENDO_API", base.c_str());
#else
    setenv("RUSTENDO_API", base.c_str(), 1);
#endif
    const auto dir = std::filesystem::temp_directory_path() / "nx_rustendo_test";
    std::filesystem::create_directories(dir);
    rustendo::set_data_root(dir.string());
    rustendo::set_game_version("3.0.3");

    CHECK(rustendo::mode() == rustendo::Mode::Rustendo);  // RUSTENDO_API: a developer's own server
    CHECK(rustendo::api() == base);

    // RFC 7636 appendix B: the S256 challenge of its example verifier.
    CHECK(rustendo::pkce_challenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk") ==
          "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
    CHECK(rustendo::pkce_challenge("") == "47DEQpj8HBSa-_TImW-5JCeuQeRkm5NMpJWZG3hSuFU");  // SHA-256 of nothing

    rustendo::Account acc;
    acc.signed_in = true;
    acc.access_token = "access-1";
    acc.refresh_token = "refresh-1";
    acc.access_expires_unix = 4102444800ull;  // 2100: no refresh needed
    acc.pid = 1800000042;
    rustendo::set_account(acc);
    CHECK(rustendo::online_services_active());

    CHECK(rustendo::ensure_online_identity());
    const rustendo::Account got = rustendo::account();
    CHECK(got.nex_token == "eyJ.abc.def");
    CHECK(rustendo::baas_id_token("3.0.3") == "eyJ.abc.def");  // signed by the server, handed over as is
    CHECK(got.nsa == 0x0123456789abcdefull);
    CHECK(got.nex_expires_unix > 0);
    CHECK(rustendo::network_service_account_id() == 1800000042ull);  // the NEX pid

    // Persisted and read back.
    rustendo::set_account({});
    rustendo::load_account();
    CHECK(rustendo::account().nsa == 0x0123456789abcdefull);
    CHECK(rustendo::account().nex_token == "eyJ.abc.def");

    // A name with JSON's special characters survives a save (escaped) and a load.
    {
        rustendo::Account quoted = rustendo::account();
        quoted.username = "Na\"me\\x";
        rustendo::set_account(quoted);
        CHECK(rustendo::save_account());
        rustendo::set_account({});
        rustendo::load_account();
        CHECK(rustendo::account().username == "Na\"me\\x");
        CHECK(rustendo::account().refresh_token == quoted.refresh_token);
        CHECK(std::filesystem::exists(dir / "rustendo_account.json"));  // a custom server's file
        CHECK(!std::filesystem::exists(dir / "rustendo_account.json.tmp"));
        rustendo::set_account(quoted);
    }

    std::vector<rustendo::Friend> fr;
    CHECK(rustendo::fetch_friends(fr));
    CHECK(fr.size() == 3);
    if (fr.size() == 3) {
        CHECK(fr[0].nsa == 0xaaaaaaaaaaaaaaaaull && fr[0].status == 2 && fr[0].favorite);
        CHECK(fr[0].app_id == "01006F8002326000");
        CHECK(fr[0].name == "Alpha");
        CHECK(fr[1].name == "Be\"ta" && fr[1].status == 0 && fr[1].nsa == 0 && !fr[1].favorite);
        CHECK(fr[2].name == "Gamma" && fr[2].nsa == 0 && fr[2].status == 1);  // malformed baas_id ignored
    }
    rustendo::friends_refresh_blocking();
    const rustendo::FriendLists lists = rustendo::friend_lists_cached();
    CHECK(lists.loaded && lists.friends.size() == 3 && lists.incoming.size() == 1 && lists.outgoing.empty());
    if (lists.incoming.size() == 1) CHECK(lists.incoming[0].friend_code == "SW-4444-4444-4444");

    // Local Only: no account, the id a never-signed-in player has.
    rustendo::set_mode_override("local");
    rustendo::load_account();
    CHECK(!rustendo::signed_in() && !rustendo::online_services_active());
    CHECK(rustendo::network_service_account_id() == 0x1234ABCD5678EF90ull);
    rustendo::set_mode_override("");

    using RT = rustendo::RedirectTarget;
    CHECK(rustendo::classify_host("nncs2-lp1.n.n.srv.nintendo.net") == RT::Nat);
    CHECK(rustendo::classify_host("g2df33d01-lp1.p.srv.nintendo.net") == RT::Nat);
    CHECK(rustendo::classify_host("api.hac.lp1.acbaa.srv.nintendo.net.") == RT::Server);
    CHECK(rustendo::classify_host("nintendo.net.evil.com") == RT::None);
    CHECK(rustendo::classify_host("example.com") == RT::None);

    stop = true;
    server.join();
    sock_close(l);
    std::filesystem::remove_all(dir);

    std::printf(g_failures ? "rustendo_test: %d failure(s)\n" : "rustendo_test: ok\n", g_failures);
    return g_failures ? 1 : 0;
}
