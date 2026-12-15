// Our online flows (games/acnh/eventflow/PH_Online.evfl): served as EventFlow/PH_Online.bfevfl, with their entries added
// to the game's flow info table, which says what other flow files an entry calls.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace nx {

// The game's flow info table (EventFlow/Info/EventFlowInfoProduct.byml) with PH_Online's entries added; empty when the
// table can't be read, has no System_GrowUp/Continue entry, or already has them.
std::string add_online_flow_info(std::string_view info_table);

// From NookKit's install(), when the RomFS mounts: `growth` gets the table's growth (ResourceSizeTable names)
void install_online_flows(std::map<std::string, int64_t>& growth);

bool online_flows_served();
// The player asked for them (discord.join invite or public, online.auto_open; config.cpp: NX_DISCORD_JOINS,
// NX_AUTO_OPEN, set before the game and Discord start): true before the RomFS mounts too.
bool online_flows_wanted();

}  // namespace nx
