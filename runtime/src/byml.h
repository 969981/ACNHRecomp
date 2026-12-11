// BYML, Nintendo's binary tree format: NookKit's Pack patches write whole files (nookkit.cpp), and our online flows'
// entries are added to the game's EventFlow/Info/EventFlowInfoProduct.byml (online_flows.cpp).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace nx::byml {

struct Node {
    enum Kind { String, Array, Dict, Bool, Int, Float, Int64, Null } kind = Null;
    std::string str;
    std::vector<Node> arr;
    std::map<std::string, Node> dict;  // sorted, as the game looks keys up by binary search
    int64_t num = 0;                    // Bool, Int, Int64
    float f = 0;
};

// A document (version 1 to 4, "YB" little or "BY" big endian); empty when the root is not a container.
std::string write(const Node& root, bool big_endian, uint16_t version);

// A little-endian document, version 2 to 4, with the 32-bit kinds `write` writes back; a file with others (unsigned,
// 64-bit, paths) is refused with a reason in `why`.
bool parse(std::string_view file, Node& root, std::string* why = nullptr);

}  // namespace nx::byml
