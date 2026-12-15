// The online client: mode, Rustendo account session, hostname redirect, and helpers the HLE / launcher share.
// Where Rustendo's API has its own paths and fields: rustendo.h.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nx::rustendo {

enum class Mode { Local, Rustendo };  // Rustendo: rustendo.h

struct Account {
    bool signed_in = false;
    uint64_t pid = 0;  // Network ID — never log or show in UI
    std::string username;
    std::string friend_code;
    std::string access_token;
    std::string refresh_token;
    std::string nex_token;  // the game's id_token from the server (rustendo.h fetch_id_token)
    uint64_t access_expires_unix = 0;
    uint64_t nex_expires_unix = 0;
    uint64_t nsa = 0;  // baasUserID from /api/me: what a Switch on this account announces
};

struct Friend {
    uint64_t pid = 0;
    uint64_t nsa = 0;  // 0 when the server has none for this friend
    std::string name;
    std::string friend_code;
    int status = 0;  // 0 offline, 1 online, 2 playing online
    std::string app_id;  // title being played, 16 hex digits, or ""
    bool favorite = false;
};

// ---- mode / version -------------------------------------------------------------------------------------------

void set_data_root(const std::string& path);  // launcher: build data folder (account file lives here)
void set_mode_override(const std::string& mode);  // "rustendo" / "local" / "" to clear (launcher Ini)

Mode mode();  // online.mode: nextendo (default) or local
bool is_local();
bool version_ok_for_online();  // game build reports 3.0.3
std::string game_version_string();  // "" if unknown
void set_game_version(const std::string& version);  // launcher / runtime once known

// Online services (Dodo / Search) may run when Rustendo mode, signed in, and on 3.0.3.
bool online_services_active();
// LDN peer path (docs/LOCAL_PLAY.md) when online.enabled, in either mode.
bool ldn_wanted();

// ---- account persistence --------------------------------------------------------------------------------------

void load_account();   // <data root>/<rustendo::account_file()>; signed out in Local mode
bool save_account();
void clear_account();
Account account();
void set_account(Account a);
bool signed_in();

// ---- OAuth / API ----------------------------------------------------------------------------------------------

// The server's address, app id and game-server addresses: rustendo.h.

// Browser PKCE sign-in on a background thread; poll sign_in_busy / last_error.
std::string pkce_challenge(const std::string& verifier);  // S256: base64url(SHA-256(verifier)), RFC 7636
void sign_in_start();
void sign_out();
bool sign_in_busy();
std::string last_error();
void clear_error();

// Refresh the access token (1 h) and the nex token (24 h) when close to expiry; fetch the baasUserID once.
// Blocking HTTP: call from a worker thread. False when the account cannot go online (last_error() says why).
bool refresh_session();
bool fetch_nex_token();
bool ensure_online_identity();
bool fetch_friends(std::vector<Friend>& out);
// Friend list cached by a background refresh (at most every 20 s); never blocks the game.
std::vector<Friend> friends_cached();
void friends_refresh_async();
// Refresh now and wait for it, 3 s at most (EnsureFriendListAvailable, the first read): never a long stall, even with
// the server down.
void friends_refresh_blocking();

// The settings screen's Friends view: the list with the requests waiting on either side. Never blocks: it starts a
// background refresh when the copy is older than 20 s; `loaded` is false until one has come back.
struct FriendLists {
    std::vector<Friend> friends, incoming, outgoing;
    bool loaded = false;
};
FriendLists friend_lists_cached();
// Sending and answering friend requests: rustendo.h.

// Presence (POST /api/presence): published at least every 60 s while online services are active, or the server
// shows the player offline after 90 s. playing: inside an online session (nn::friends::DeclareOpenOnlinePlaySession).
void presence_start();
void presence_stop();
void presence_set_playing(bool playing);

// ---- DNS redirect ---------------------------------------------------------------------------------------------

enum class RedirectTarget { None, Server, Nat };
RedirectTarget classify_host(const std::string& host);
// When online_services_active(), Nintendo hosts resolve to server/nat IPs; else None and out_ip empty.
bool redirect_host(const std::string& host, std::string& out_ip);
void remember_sni(uint32_t ip_be, const std::string& host);  // for TLS SNI recovery
std::string host_for_ip(uint32_t ip_be);

// ---- BAAS id_token ---------------------------------------------------------------------------------------------

// The id_token the game forwards at NEX login and to the island services, as the server signed it. Empty when not
// signed in.
std::string baas_id_token(const std::string& display_version);

// Network Service Account id presented to the game: the NEX pid, else the baasUserID.
uint64_t network_service_account_id();

// One GET on a game server through the redirect address, with `host` as the TLS name (runtime only: hle_npns.cpp).
// `request` is the whole request head; the body comes back, `status` gets the HTTP status (0: no answer).
std::string game_server_get(const std::string& host, const std::string& request, int* status);

constexpr uint64_t kAcnhTitleId = 0x01006F8002326000ull;

}  // namespace nx::rustendo
