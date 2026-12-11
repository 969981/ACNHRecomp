// The ping overlay (online.show_ping): the round trip to the host of the island this player visits, by an ICMP echo
// once a second. It measures the network path to the host's address, not the game's own (Pia's) latency, and reads
// nothing when the host's router drops ICMP. The host is the one NEX's GetSessionURLs named online (nex_watch.h), or
// the local play network's node 0 (hle_ldn.cpp). A host sees no reading: only visitors do.
#pragma once

#include <cstdint>

namespace nx {

void host_ping_set_online_host(uint32_t ip);  // host byte order; 0: not visiting online (nex_watch.cpp)

constexpr int kPingNotVisiting = -2, kPingNoAnswer = -1;
// Milliseconds of the last echo, or one of the two above. Starts the pinging thread on its first call.
int host_ping_ms();
// The reading is the last router before the host, which drops pings itself (host_ping.cpp find_last_hop).
bool host_ping_near();

bool config_show_ping();  // online.show_ping, read live

}  // namespace nx
