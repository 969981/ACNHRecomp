// BYML (runtime/src/byml.cpp): what it writes reads back the same, with the key and string tables Nintendo's files
// have (sorted, each text once).
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "byml.h"

using nx::byml::Node;

static int failures = 0;
#define CHECK(c) ((c) ? void() : void((std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c), failures++)))

static uint32_t u32(const std::string& d, size_t at) {
    uint32_t v;
    std::memcpy(&v, d.data() + at, 4);
    return v;
}

// The texts of the table at `at`: count (u24), count + 1 offsets from the table, then the texts
static std::vector<std::string> table(const std::string& d, uint32_t at) {
    std::vector<std::string> out;
    const uint32_t n = uint8_t(d[at + 1]) | uint8_t(d[at + 2]) << 8 | uint8_t(d[at + 3]) << 16;
    for (uint32_t i = 0; i < n; i++) out.emplace_back(d.c_str() + at + u32(d, at + 4 + 4 * i));
    return out;
}

static Node text(const char* s) {
    Node n;
    n.kind = Node::String, n.str = s;
    return n;
}

static Node sample() {
    Node root, flow, entry, list, empty, count, on;
    list.kind = Node::Array, list.arr = {text("System_GrowUp"), text("System_DateTimeNg")};
    entry.kind = Node::Dict, entry.dict["subfile"] = list;
    empty.kind = Node::Array;
    flow.kind = Node::Dict, flow.dict["Continue"] = entry, flow.dict["Empty"] = empty;
    count.kind = Node::Int, count.num = -7;
    on.kind = Node::Bool, on.num = 1;
    root.kind = Node::Dict, root.dict["System_GrowUp"] = flow, root.dict["Count"] = count, root.dict["On"] = on;
    return root;
}

static void round_trip_small() {
    const std::string file = nx::byml::write(sample(), false, 3);
    Node back;
    std::string why;
    CHECK(nx::byml::parse(file, back, &why));
    CHECK(why.empty());
    CHECK(nx::byml::write(back, false, 3) == file);
    const Node& list = back.dict["System_GrowUp"].dict["Continue"].dict["subfile"];
    CHECK(list.kind == Node::Array && list.arr.size() == 2 && list.arr[1].str == "System_DateTimeNg");
    CHECK(back.dict["Count"].kind == Node::Int && back.dict["Count"].num == -7);
    CHECK(back.dict["On"].kind == Node::Bool && back.dict["On"].num == 1);
}

static void keys_sorted() {
    Node root, list;
    list.kind = Node::Array, list.arr = {text("same"), text("Z")};
    root.kind = Node::Dict, root.dict["b"] = text("same"), root.dict["a"] = list;
    const std::string file = nx::byml::write(root, false, 3);
    CHECK(file.substr(0, 2) == "YB");
    CHECK(table(file, u32(file, 4)) == (std::vector<std::string>{"a", "b"}));
    CHECK(table(file, u32(file, 8)) == (std::vector<std::string>{"Z", "same"}));
}

// A kind the writer can't give back (an unsigned value, 0xd3) is refused, not read as another
static void rejects_unsigned() {
    const unsigned char bytes[] = {
        'Y', 'B', 3, 0, 0x10, 0, 0, 0, 0, 0, 0, 0, 0x20, 0, 0, 0,  // header: keys, no strings, root
        0xc2, 1, 0, 0, 12, 0, 0, 0, 14, 0, 0, 0, 'a', 0, 0, 0,      // keys
        0xc1, 1, 0, 0, 0, 0, 0, 0xd3, 5, 0, 0, 0};                  // root: a -> 5u
    std::string file(reinterpret_cast<const char*>(bytes), sizeof bytes);
    Node back;
    std::string why;
    CHECK(!nx::byml::parse(file, back, &why));
    CHECK(!why.empty());
    file[0x27] = char(0xd1);  // the same as a signed value reads
    CHECK(nx::byml::parse(file, back, &why) && back.dict["a"].kind == Node::Int && back.dict["a"].num == 5);
}

static void rejects_bad_magic() {
    std::string file = nx::byml::write(sample(), false, 3);
    file[0] = 'X';
    Node back;
    std::string why;
    CHECK(!nx::byml::parse(file, back, &why));
    CHECK(!why.empty());
    CHECK(!nx::byml::parse(file.substr(0, 10), back, &why));
}

int main() {
    round_trip_small();
    keys_sorted();
    rejects_unsigned();
    rejects_bad_magic();
    if (!failures) std::printf("byml: ok\n");
    return failures != 0;
}
