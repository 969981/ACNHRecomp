// online_join.h
#include "online_join.h"

#include <mutex>

namespace nx {

namespace {

constexpr auto kJoinWaits = std::chrono::minutes(5);  // a join Discord gave long ago is not what the player wants now

std::mutex g_lock;
OnlineHost g_host;
std::optional<std::string> g_join;
std::chrono::steady_clock::time_point g_join_at;

bool pending(std::chrono::steady_clock::time_point now) { return g_join && now - g_join_at <= kJoinWaits; }

}  // namespace

void online_publish_host(const OnlineHost& h) {
    std::lock_guard lk(g_lock);
    g_host = h;
}

OnlineHost online_host() {
    std::lock_guard lk(g_lock);
    return g_host;
}

void online_post_join(const std::string& code, std::chrono::steady_clock::time_point now) {
    std::lock_guard lk(g_lock);
    g_join = code;
    g_join_at = now;
}

std::optional<std::string> online_take_join(std::chrono::steady_clock::time_point now) {
    std::lock_guard lk(g_lock);
    std::optional<std::string> join = pending(now) ? g_join : std::nullopt;
    g_join.reset();
    return join;
}

bool online_join_pending(std::chrono::steady_clock::time_point now) {
    std::lock_guard lk(g_lock);
    return pending(now);
}

}  // namespace nx
