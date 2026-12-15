// The join waiting for the game (runtime/src/online_join.cpp): Discord posts it from its thread, the game takes it
// once; one that waited more than 5 minutes is dropped.
#include <cstdio>
#include <string>

#include "online_join.h"

using namespace std::chrono;

static int failures = 0;
#define CHECK(c) ((c) ? void() : void((std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c), failures++)))

static void pending_join_expires() {
    const auto t = steady_clock::now();
    nx::online_post_join("4BYHL", t);
    CHECK(nx::online_join_pending(t + minutes(4) + seconds(59)));
    CHECK(nx::online_take_join(t + minutes(4) + seconds(59)) == "4BYHL");
    nx::online_post_join("4BYHL", t);
    CHECK(!nx::online_join_pending(t + minutes(5) + seconds(1)));
    CHECK(!nx::online_take_join(t + minutes(5) + seconds(1)));
}

static void join_replaced() {
    const auto t = steady_clock::now();
    nx::online_post_join("AAAAA", t);
    nx::online_post_join("BBBBB", t);
    CHECK(nx::online_take_join(t) == "BBBBB");
}

static void take_clears() {
    const auto t = steady_clock::now();
    nx::online_post_join("CCCCC", t);
    CHECK(nx::online_take_join(t));
    CHECK(!nx::online_join_pending(t));
    CHECK(!nx::online_take_join(t));
}

static void host_round_trip() {
    nx::OnlineHost h;
    h.hosting = true, h.gate = 2, h.members = 3, h.max = 8, h.code = "4BYHL";
    nx::online_publish_host(h);
    const nx::OnlineHost back = nx::online_host();
    CHECK(back.hosting && back.gate == 2 && back.members == 3 && back.max == 8 && back.code == "4BYHL");
}

// A join is not made while the player is in a session: online, or Local Play in either role
static void busy_in_any_session() {
    nx::OnlineHost h;
    CHECK(!nx::join_busy(h, false));
    CHECK(nx::join_busy(h, true));
    h.visiting = true;
    CHECK(nx::join_busy(h, false));
    h = {}, h.hosting = true;
    CHECK(nx::join_busy(h, false));
}

int main() {
    busy_in_any_session();
    pending_join_expires();
    join_replaced();
    take_clears();
    host_round_trip();
    if (!failures) std::printf("online_join: ok\n");
    return failures != 0;
}
