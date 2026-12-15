#include "users.h"

#include "ini_file.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

#include <nx/runtime.h>

#include "platform.h"
#include "save_storage.h"

namespace nx {

namespace {

// The user every earlier version had (kept so existing saves load unchanged).
constexpr uint64_t kFirstLo = 0x0000000000000001ull, kFirstHi = 0x4E58485553455231ull;

std::mutex g_users_mtx;
std::vector<UserInfo> g_users;
bool g_loaded = false;
// users.txt is there but couldn't be read whole: it is never written then, or the other users would be lost.
bool g_kept = false;
UserInfo g_last;
bool g_have_last = false;

std::filesystem::path users_path() { return std::filesystem::u8path(plat::data_root()) / "users.txt"; }

std::string hex_uid(uint64_t lo, uint64_t hi) {
    char b[40];
    std::snprintf(b, sizeof b, "%016llx%016llx", (unsigned long long)hi, (unsigned long long)lo);
    return b;
}

bool save_locked() {
    if (g_kept) return false;
    std::string text;
    for (auto& u : g_users) text += hex_uid(u.lo, u.hi) + ' ' + u.nickname + '\n';
    std::string why;
    if (save_storage::write_whole(users_path(), text, &why)) return true;
    log("users: %s", why.c_str());
    return false;
}

// The first user's nickname: NX_USER_NAME, else the host account's name, else "Player" (at most 10 characters,
// what the console allows).
std::string default_user_name() {
    const char* n = std::getenv("NX_USER_NAME");
    if (!n || !*n) n = std::getenv("USER");
    if (!n || !*n) n = std::getenv("USERNAME");
    std::string s = n && *n ? n : "Player";
    if (s.size() > 10) s.resize(10);
    return s;
}

void load_locked() {
    if (g_loaded) return;
    g_loaded = true;
    std::string text;
    const IniRead read = read_ini(users_path(), text);
    bool bad = read == IniRead::Failed;
    std::istringstream f(text);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        UserInfo u;
        bool ok = line.size() >= 33 && line[32] == ' ';
        if (ok) {
            try {
                size_t a = 0, b = 0;
                u.hi = std::stoull(line.substr(0, 16), &a, 16);
                u.lo = std::stoull(line.substr(16, 16), &b, 16);
                ok = a == 16 && b == 16;
            } catch (...) {
                ok = false;
            }
        }
        u.nickname = ok ? line.substr(33) : std::string();
        if (u.nickname.size() > 31) u.nickname.resize(31);
        ok = ok && u.valid();
        if (ok && g_users.size() < kMaxUsers) g_users.push_back(u);
        bad |= !ok;  // a line of a newer version, or a damaged file: kept for it, and for the player
    }
    if (bad) {
        g_kept = true;
        log("users: %s can't be read whole: it is kept as it is, and no user is added or changed until it can be",
            users_path().string().c_str());
    }
    if (g_users.empty()) {
        g_users.push_back({kFirstLo, kFirstHi, default_user_name()});
        if (save_locked()) log("users: created %s/users.txt with the first user", plat::data_root().c_str());
    }
    for (auto& u : g_users) log("users: %s %s", hex_uid(u.lo, u.hi).c_str(), u.nickname.c_str());
}

}  // namespace

std::vector<UserInfo> users_all() {
    std::lock_guard lk(g_users_mtx);
    load_locked();
    return g_users;
}

bool user_find(uint64_t lo, uint64_t hi, UserInfo* out) {
    for (auto& u : users_all())
        if (u.lo == lo && u.hi == hi) {
            if (out) *out = u;
            return true;
        }
    return false;
}

UserInfo user_create() {
    std::lock_guard lk(g_users_mtx);
    load_locked();
    if (g_users.size() >= kMaxUsers || g_kept) return {};  // a user that wouldn't be kept: its save would have no name
    uint64_t next_lo = 0;
    for (auto& u : g_users) next_lo = std::max(next_lo, u.lo);
    UserInfo n;
    n.lo = next_lo + 1;
    n.hi = kFirstHi;
    for (size_t k = g_users.size() + 1;; k++) {
        std::string name = "Player " + std::to_string(k);
        bool used = false;
        for (auto& u : g_users) used |= u.nickname == name;
        if (!used) {
            n.nickname = name;
            break;
        }
    }
    g_users.push_back(n);
    if (!save_locked()) {
        g_users.pop_back();
        return {};
    }
    log("users: created user %s %s", hex_uid(n.lo, n.hi).c_str(), n.nickname.c_str());
    return n;
}

namespace {
std::filesystem::path next_path() { return std::filesystem::u8path(plat::data_root()) / "user" / "next_user.txt"; }
}  // namespace

UserInfo user_boot() {
    auto all = users_all();
    if (const char* e = std::getenv("NX_USER")) {
        int n = std::atoi(e);
        if (n >= 1 && size_t(n) <= all.size()) return all[size_t(n) - 1];
    }
    std::ifstream f(next_path());
    std::string uid;
    if (f >> uid) {
        for (char& c : uid) c = char(std::tolower(static_cast<unsigned char>(c)));  // one written by hand
        for (auto& u : all)
            if (hex_uid(u.lo, u.hi) == uid) return u;
    }
    return all.front();
}

void user_set_next(uint64_t lo, uint64_t hi) {
    std::error_code ec;
    std::filesystem::create_directories(next_path().parent_path(), ec);
    std::string why;  // whole or not at all: a cut file would boot the first user
    if (!save_storage::write_whole(next_path(), hex_uid(lo, hi) + '\n', &why)) log("users: %s", why.c_str());
}

void user_opened(uint64_t lo, uint64_t hi) {
    UserInfo u;
    if (!user_find(lo, hi, &u)) return;
    std::lock_guard lk(g_users_mtx);
    g_last = u;
    g_have_last = true;
}

UserInfo user_last_opened() {
    {
        std::lock_guard lk(g_users_mtx);
        if (g_have_last) return g_last;
    }
    return user_boot();
}

std::string user_save_dir(uint64_t lo, uint64_t hi) {
    if (lo == kFirstLo && hi == kFirstHi) return "save";
    return "save_" + hex_uid(lo, hi);
}

}  // namespace nx
