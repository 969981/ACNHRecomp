// Our online flows (online_flows.h). A flow's `run` into another file needs that file in its entry's subfile list
// (the spike's join without it failed to find System_ServerRegistration): JoinFromTitle runs what
// System_GrowUp/Continue does, so it gets that entry's list as the game has it, plus the files it calls itself.
#include "online_flows.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>

#include <nx/runtime.h>

#include "byml.h"
#include "nookkit.h"

namespace nx {

namespace {

#include "online_flow.inc"

constexpr const char* kFlow = "EventFlow/PH_Online.bfevfl";
constexpr const char* kInfo = "EventFlow/Info/EventFlowInfoProduct.byml";
std::atomic<bool> g_served{false};

byml::Node subfiles(const std::vector<std::string>& names) {
    byml::Node list, entry;
    list.kind = byml::Node::Array;
    for (const std::string& name : names) {
        byml::Node& n = list.arr.emplace_back();
        n.kind = byml::Node::String, n.str = name;
    }
    entry.kind = byml::Node::Dict;
    entry.dict["subfile"] = std::move(list);
    return entry;
}

const byml::Node* find(const byml::Node* n, const char* key) {
    if (!n || n->kind != byml::Node::Dict) return nullptr;
    const auto it = n->dict.find(key);
    return it != n->dict.end() ? &it->second : nullptr;
}

}  // namespace

std::string add_online_flow_info(std::string_view info_table) {
    byml::Node root;
    if (!byml::parse(info_table, root) || root.kind != byml::Node::Dict || root.dict.count("PH_Online")) return {};
    const byml::Node* list = find(find(find(&root, "System_GrowUp"), "Continue"), "subfile");
    if (!list || list->kind != byml::Node::Array) return {};

    std::vector<std::string> title{"System_GrowUp"};
    for (const byml::Node& item : list->arr)
        if (item.kind == byml::Node::String) title.push_back(item.str);
    if (std::find(title.begin(), title.end(), "System_ServerRegistration") == title.end())
        title.push_back("System_ServerRegistration");

    byml::Node& flow = root.dict["PH_Online"];
    flow.kind = byml::Node::Dict;
    flow.dict["JoinFromIsland"] = subfiles({"System_ServerRegistration"});
    flow.dict["JoinFromTitle"] = subfiles(title);
    flow.dict["OpenGate"] = subfiles({"System_ServerRegistration"});
    return byml::write(root, false, uint16_t(uint8_t(info_table[2]) | uint8_t(info_table[3]) << 8));
}

void install_online_flows(std::map<std::string, int64_t>& growth) {
    // Only for a player who asked for them (discord.join invite or public, online.auto_open): they change a system
    // flows' table of the game, so the others' game keeps the original.
    if (!online_flows_wanted()) {
        log("online: Discord joins and opening the gate automatically are off: our flows aren't served");
        return;
    }
    const std::string table = read_game_file(kInfo);
    std::string patched = add_online_flow_info(table);
    if (patched.empty()) {
        log("online: %s can't take our flows' entries: joining and opening the gate from Discord are off", kInfo);
        return;
    }
    grew(growth, kInfo, table.size(), patched.size());
    add_virtual_file(kInfo, std::move(patched));
    add_virtual_file(kFlow, std::string(reinterpret_cast<const char*>(kOnlineFlow), sizeof kOnlineFlow));
    g_served = true;
    log("online: serving %s and its entries in %s", kFlow, kInfo);
}

bool online_flows_served() { return g_served; }

bool online_flows_wanted() {
    auto on = [](const char* name) {
        const char* v = std::getenv(name);
        return v && v[0] == '1';
    };
    return on("NX_DISCORD_JOINS") || on("NX_AUTO_OPEN");
}

}  // namespace nx
