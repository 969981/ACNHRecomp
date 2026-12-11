// The online flows' info entries (runtime/src/online_flows.cpp): PH_Online is added to the game's flow info table with
// JoinFromTitle calling what System_GrowUp/Continue calls, and nothing else in the table changes.
#include <cstdarg>
#include <cstdio>
#include <map>
#include <string>

#include "byml.h"
#include "online_flows.h"

using nx::byml::Node;

namespace nx {
void log(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    va_end(a);
    std::printf("\n");
}
void add_virtual_file(const std::string&, std::string) {}
std::string read_game_file(const std::string&) { return {}; }
void grew(std::map<std::string, int64_t>&, const std::string&, size_t, size_t) {}
}  // namespace nx

static int failures = 0;
#define CHECK(c) ((c) ? void() : void((std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c), failures++)))

static Node subfiles(std::initializer_list<const char*> names) {
    Node list, entry;
    list.kind = Node::Array;
    for (const char* name : names) {
        Node n;
        n.kind = Node::String, n.str = name;
        list.arr.push_back(n);
    }
    entry.kind = Node::Dict, entry.dict["subfile"] = list;
    return entry;
}

static Node table() {
    Node growup, other, root;
    growup.kind = Node::Dict, growup.dict["Continue"] = subfiles({"A", "B"}), growup.dict["AfterNet"] = subfiles({"C"});
    other.kind = Node::Dict, other.dict["X"] = subfiles({});
    root.kind = Node::Dict, root.dict["System_GrowUp"] = growup, root.dict["Other"] = other;
    return root;
}

static std::string file(const Node& root) { return nx::byml::write(root, false, 3); }

static std::vector<std::string> names(const Node& flow, const char* entry) {
    std::vector<std::string> out;
    if (auto e = flow.dict.find(entry); e != flow.dict.end())
        if (auto list = e->second.dict.find("subfile"); list != e->second.dict.end())
            for (const Node& item : list->second.arr) out.push_back(item.str);
    return out;
}

static void adds_entries() {
    Node out;
    CHECK(nx::byml::parse(nx::add_online_flow_info(file(table())), out));
    const Node& flow = out.dict["PH_Online"];
    CHECK(flow.dict.size() == 3);
    using V = std::vector<std::string>;
    CHECK(names(flow, "JoinFromIsland") == V{"System_ServerRegistration"});
    CHECK(names(flow, "OpenGate") == V{"System_ServerRegistration"});
    CHECK(names(flow, "JoinFromTitle") == (V{"System_GrowUp", "A", "B", "System_ServerRegistration"}));
}

static void keeps_others() {
    Node out;
    CHECK(nx::byml::parse(nx::add_online_flow_info(file(table())), out));
    out.dict.erase("PH_Online");
    CHECK(file(out) == file(table()));
}

static void idempotent() {
    const std::string once = nx::add_online_flow_info(file(table()));
    CHECK(!once.empty());
    CHECK(nx::add_online_flow_info(once).empty());
}

static void needs_continue() {
    Node root = table();
    root.dict["System_GrowUp"].dict.clear();
    CHECK(nx::add_online_flow_info(file(root)).empty());
    CHECK(nx::add_online_flow_info("not a table").empty());
}

int main() {
    adds_entries();
    keeps_others();
    idempotent();
    needs_continue();
    if (!failures) std::printf("online_flows: ok\n");
    return failures != 0;
}
