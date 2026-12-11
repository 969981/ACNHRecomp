# Rustendo

Rustendo is a self-hostable server for ACNH's online play, offered as an alternative to [Nextendo](NEXTENDO.md).
Choose **Rustendo** as the network mode (launcher, or in-game Settings > Online), or in `config.ini`:

```ini
[online]
mode = rustendo
```

Its account API is a variant of Nextendo's, so sign-in, friends and presence run through the same code
(`nextendo.cpp`); what differs, and what only Rustendo has, is in `runtime/src/rustendo.cpp` (`rustendo.h`).

## Servers

By default the game plays on the live server: browser sign-in at `https://rustendo.network`, game servers at
`188.40.72.254`. The website is behind Cloudflare, which passes only its HTTPS, so the Nintendo names go to the
server's own address. The NAT check needs two different IPv4 addresses, both answering on UDP 10025: `nncs1` is
`188.40.72.254`, `nncs2` is `188.40.72.239`.

**Custom server** (under the sign-in button) chooses another Rustendo server, with its domain, server IP and NAT
check IP:

```ini
[online]
mode = rustendo
rustendo.custom = 1
rustendo_api = http://127.0.0.1:8090
rustendo.server = 127.0.0.1
rustendo.nat = 127.0.0.2
rustendo.tls_pins = <base64 sha256 of the server's public key>
```

| Key | Purpose | Default |
|---|---|---|
| `rustendo_api` | The server's website, for browser sign-in and the API | `http://127.0.0.1:8090` |
| `rustendo.server` | Address the Nintendo names resolve to: an IP (IPv4 or IPv6), or a host name not behind a proxy | `127.0.0.1` |
| `rustendo.nat` | Second NAT-check address; must differ from `rustendo.server` | `127.0.0.2` |
| `rustendo.tls_pins` | The game servers' keys, comma-separated (the log names a refused key) | none |

The environment variables `RUSTENDO_API`, `RUSTENDO_SERVER_IP` and `RUSTENDO_NAT_IP` override these; `RUSTENDO_API`
also turns on Rustendo mode and Custom server.

## Sign-in and tokens

Sign in on the website and press **Allow** (OAuth with PKCE and a loopback redirect: the password never reaches
Project Dodo). The game's `id_token` comes signed by the server (`GET /api/game/id-token`).

The sign-in is kept in `<data root>/rustendo_network_account.json` (live server) or `rustendo_account.json` (custom
server), apart from Nextendo's, so switching never sends one server's tokens to another. Do not share those files.

Online play needs only a confirmed e-mail address on the account: the server refuses a game token until it is
confirmed. Island Backups (cloud saves) also need the account's Discord linked.

On Rustendo the game names players by their NEX pid, which the game servers know them by. A save taken online under
another network's id belongs to that account.

## TLS

As with Nextendo, the game servers' public key is pinned instead of checking a certificate chain. The live server's
key is built in; a custom server's goes in `rustendo.tls_pins`.

When a game server presents another key, the game asks the website (`GET /api/tls-pins`, at most once a minute) and
accepts the keys it announces, so a replaced certificate needs no new build. It asks only over HTTPS, where the
website's own certificate vouches for the answer: a custom server at an `http://` address still needs
`rustendo.tls_pins`.

## IPv6 servers

The Switch speaks IPv4 only. When the server's address is IPv6 (a host with no public IPv4), the game is given a
placeholder IPv4 for it from `198.18.0.0/15`, and host sockets are dual-stack IPv6 ones (`hle_hostnet.cpp`). With an
IPv4 server nothing changes.

## Rustendo-only services

| Service | Where | What |
|---|---|---|
| Island Backups | `hle_olsc.cpp` | Each backup is also uploaded to the server (`/api/saves`, one per account; retried at the next boot when it fails). The restore list offers the server's copy when it is newer than this computer's. Needs the `saves` scope. |
| Server status | `rustendo_status.cpp` | **Check server status** on the Online page reads the server's own status page (`/api/status`: each service operational, degraded or outage) and checks that this computer reaches the game servers. |
| BCAT | `hle_bcat.cpp` | The delivery cache (events) is synced from `/api/bcat` once per boot into `<data root>/bcat/<title id>/`. Offline, the last synced files are kept. |

## Error codes

What the website refuses shows on the Online page (Settings > Online, and the launcher) as a line that says what to
do: an e-mail address that isn't confirmed, a suspended account, a sign-in that expired or lacks a permission, Island
Backups without a linked Discord, or the server not answering. Those happen before the game logs in, or outside the
game, so the game shows no code for them.

The codes the game shows come from two places. `2306-xxxx` is the game server's answer (a NEX result): Rustendo picks
the result, and the game turns it into the code. `2618-xxxx` comes from the game's peer-to-peer library (Pia): the
players' own connections, not a server answer. The names are from the NintendoClients wiki's
[Switch error codes](https://github.com/kinnay/NintendoClients/wiki/Switch-Error-Codes); the NEX results Rustendo
sends were matched to them by name, not checked in game.

### Codes Rustendo sends

| Code | Name | When Rustendo sends it | What to do |
|---|---|---|---|
| `2306-0103` | Core::NotImplemented | The game called a method Rustendo doesn't have yet. One server log shows MatchmakeExtension method 5 refused this way, over and over | Nothing on the player's side; send the log |
| `2306-0111` | Core::InvalidArgument | A request the server couldn't read | Send the log |
| `2306-0303` | RendezVous::InvalidUsername | The game server refused the sign-in token: unreadable, wrongly signed or expired. Retail and Nextendo show `2306-0802` for a refused token | Sign out, sign in again and restart the game |
| `2306-0318` | RendezVous::SessionVoid | The island's session is gone: the gates closed between finding it and joining | Ask for a new Dodo code |
| `2306-0322` | RendezVous::SessionFull | The island already has its eight players | Wait for someone to leave |
| `2306-0333` | RendezVous::InvalidOperation | A matchmaking call that doesn't fit the session's state | Send the log |
| `2306-0334` | RendezVous::NotParticipatedGathering | The game acted on a session it isn't in | Send the log |
| `2306-0335` | RendezVous::MatchmakeSessionUserPasswordUnmatch | A wrong Dodo code | Check the code |
| `2306-0336` | RendezVous::MatchmakeSessionSystemPasswordUnmatch | The session's system password didn't match | Send the log |
| `2306-0339` | RendezVous::PermissionDenied | Only the host may do this (closing the gates, changing the session) | Send the log if it happens to the host |
| `2306-0341` | RendezVous::SessionClosed | The host closed the gates | Ask the host to open them again |

An outdated game version is refused by the server's `dauth` before the game server, so the game doesn't show
`2306-0819` (ApplicationVersionIsOld) as it does on Nextendo; which code it shows instead isn't known yet. A
suspended account and an unconfirmed e-mail address are refused by the website, before the game logs in (above).

### Codes from the players' connections

| Code | Name | What it means here | What to do |
|---|---|---|---|
| `2306-0502` | Transport::ConnectionFailure | Sign-in worked, but the connection to the secure game server never got through | Check **Check server status**; a firewall or network that blocks the game server's port can cause it |
| `2618-0201` | ResultNatCheckFailed | The NAT check didn't finish: the second check address (`rustendo.nat`) never answered | On a custom server, check that the second NAT-check address is set, differs from the first, and answers on UDP |
| `2618-0502` | ResultStationConnectionFailed | The game waited for another player who never arrived | Try again; both players' logs help |
| `2618-0510` | ResultStationConnectionNatTraversalFailedUnknown | Two players whose connections can't reach each other | Try another network |
| `2618-0513` | ResultNatTraversalFailedBothEim | No direct connection between the two players | Try another network; either player's network can be the cause |
| `2618-0515` | ResultNatTraversalFailedLocalEimRemoteEdm | No direct connection: this player's NAT keeps one outside port for every address, the other player's NAT check found one that changes it (symmetric). Seen right after a server fix, while one player's game still held its NAT check from before it | The other player restarts the game, then tries again; if it goes on, that player's network is symmetric and needs another network |
| `2618-0519` | ResultRelayFailedRelayNumLimit | The direct connection failed and so did the relay the game tried after it | Try another network |
| `2618-0521` | ResultNatTraversalRequestTimeout | The request to connect to the other player timed out. | Try another network (Wi-Fi or mobile data); send both players' logs if it goes on |

What players' logs showed for these codes on Nextendo is in [NEXTENDO.md](NEXTENDO.md). Nextendo's own wiki also
lists codes its game server picks for account reasons (`2306-0803` to `2306-0820`: no Discord, e-mail not confirmed,
online elsewhere...); Rustendo doesn't send those.
