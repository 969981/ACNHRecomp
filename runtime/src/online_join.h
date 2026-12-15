// What the game thread and Discord's thread share about online play: the player's own session, as the game thread
// reads it each frame, and a join waiting for the game to make it.
#pragma once

#include <chrono>
#include <optional>
#include <string>

namespace nx {

struct OnlineHost {
    bool hosting = false;   // the player's gate is open, by Dodo Code
    bool visiting = false;  // the player is on someone else's island
    int gate = 0, members = 0, max = 0;
    std::string code;  // the Dodo Code while hosting or visiting
};

// The player is in a session a join must leave alone: hosting or visiting online, or in Local Play (local_play:
// hle_ldn.h's ldn_net_up(), which a game thread or Discord's may ask)
inline bool join_busy(const OnlineHost& h, bool local_play) { return h.hosting || h.visiting || local_play; }

void online_publish_host(const OnlineHost& h);  // game thread, each frame
OnlineHost online_host();                       // any thread

// A join by Dodo Code (any thread); replaces one already waiting. It waits at most 5 minutes for the game to take it.
void online_post_join(const std::string& code, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
std::optional<std::string> online_take_join(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
bool online_join_pending(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

}  // namespace nx
