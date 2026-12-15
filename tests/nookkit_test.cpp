// NookKit JSON patches (runtime/src/nookkit.cpp) on the game's own files:
//   nookkit_test <romfs> [<bcsv> <byml>]   (the RomFS with the update applied, e.g. <data root>/extract/romfs)
//   nookkit_test --selftest                (no game files: made-up packs, for ctest; the river jump setting)
// Every msbt of the USen archives rebuilds to its own bytes; a message patch replaces a message and adds one; a bcsv
// patch replaces and adds rows; a pack patch replaces a BYML; bad patches fail. <bcsv> and <byml>, NookKit's own
// output for the same patches (its nookkit-formats crate), are compared byte for byte when given.
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "nookkit.h"

namespace nx {
void log(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    std::vprintf(fmt, a);
    va_end(a);
    std::printf("\n");
}
// The glue's (install) dependencies, unused here.
std::string g_root;
std::string read_file(const std::string& path) {
    std::string s;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
        std::fclose(f);
    }
    return s;
}
std::string read_game_file(const std::string& rel) { return read_file(g_root + "/" + rel); }
void add_virtual_file(const std::string&, std::string) {}
std::vector<std::string> romfs_mod_roots() { return {}; }
}  // namespace nx

using namespace nx;

static int failures = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c), failures++; \
    } while (0)

// The game's own files use no more of their heaps than resource_size says.
static void resource_sizes(const std::string& romfs) {
    namespace fs = std::filesystem;
    const std::string packed =
        nookkit::raise_rstb(read_file(romfs + "/System/Resource/ResourceSizeTable.srsizetable"), {});
    std::string table;  // packed has literals only: a byte of flags before each eight
    for (size_t p = 17; p < packed.size(); p += 9) table.append(packed, p, 8);
    auto word = [&](size_t at) {
        uint32_t v;
        std::memcpy(&v, table.data() + at, 4);
        return v;
    };
    CHECK(table.compare(0, 4, "RSTC") == 0);
    std::map<uint32_t, uint32_t> sizes;
    for (size_t k = 0; k < word(4); k++) sizes[word(12 + k * 12)] = word(16 + k * 12);

    int checked = 0;
    for (auto& e : fs::recursive_directory_iterator(romfs)) {
        if (!e.is_regular_file()) continue;
        const auto u = fs::relative(e.path(), romfs).generic_u8string();
        std::string name(u.begin(), u.end());
        if (name.size() > 3 && name.compare(name.size() - 3, 3, ".zs") == 0) name.resize(name.size() - 3);
        uint32_t crc = 0xFFFFFFFF;
        for (char ch : name) {
            crc ^= uint8_t(ch);
            for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (0xEDB88320 & (0 - (crc & 1)));
        }
        auto it = sizes.find(~crc);
        if (it == sizes.end() || name == "Model/SysClothWind.Nin_NX_NVN") continue;
        checked++;
        const int64_t size = nookkit::resource_size(name, read_file(e.path().string()));
        if (size < it->second) std::printf("FAIL %s: %lld < %u\n", name.c_str(), (long long)size, it->second), failures++;
    }
    std::printf("%d resource sizes\n", checked);
    CHECK(checked > 0);
}

// A mod converted to JSON (NookKit/Bcsv/*.json, NookKit/Message/*.json) against the binary mod it came from: every
// patched table must equal the mod's byte for byte, every patched message archive hold the mod's messages.
static int verify(const std::string& romfs, const std::string& nookkit, const std::string& mod) {
    g_root = romfs;
    namespace fs = std::filesystem;
    nookkit::BcsvPatches b;
    nookkit::Patches m;
    std::string err;
    for (auto& e : fs::directory_iterator(nookkit + "/Bcsv"))
        if (!b.add(e.path().filename().string(), read_file(e.path().string()), &err)) std::printf("%s\n", err.c_str()), failures++;
    if (fs::is_directory(nookkit + "/Message"))
        for (auto& e : fs::directory_iterator(nookkit + "/Message"))
            if (!m.add(e.path().filename().string(), read_file(e.path().string()), &err)) std::printf("%s\n", err.c_str()), failures++;
    for (auto& [file, src] : b.files) {
        int replaced = 0, added = 0;
        std::string out = b.apply(file, read_game_file("Bcsv/" + file + ".bcsv"), &replaced, &added);
        bool same = out == read_file(mod + "/Bcsv/" + file + ".bcsv");
        std::printf("Bcsv/%s.bcsv: %d replaced, %d added: %s\n", file.c_str(), replaced, added, same ? "same as the mod" : "DIFFERENT");
        failures += !same;
    }
    for (auto& [file, patch] : m.files) {
        std::map<std::string, const nookkit::FilePatch*> files{{file, &patch}};
        for (const char* locale : {"USen", "USes", "USfr", "EUen", "EUde", "EUes", "EUfr", "EUit", "EUnl", "EUru", "JPja", "KRko", "CNzh", "TWzh"}) {
            std::string path = "Message/" + patch.archive + "_" + locale + ".sarc.zs";
            int n = 0;
            size_t before = 0, after = 0;
            std::string out = nookkit::patch_archive(read_game_file(path), locale, files, &n, &before, &after);
            std::string want = read_file(mod + "/" + path);
            int bad = 0;
            for (auto& [label, msg] : patch.labels)
                bad += nookkit::message_text(out, file, label) != nookkit::message_text(want, file, label);
            if (bad) std::printf("%s %s: %d messages differ from the mod\n", path.c_str(), file.c_str(), bad);
            failures += bad;
        }
        std::printf("Message %s/%s: %zu messages checked in every locale\n", patch.archive.c_str(), file.c_str(), patch.labels.size());
    }
    std::printf(failures ? "%d failures\n" : "ok\n", failures);
    return failures != 0;
}


// ---- --selftest: made-up files only (no game data) -----------------------------------------------------------------

// A SARC (little endian, as the Switch's) of `files` in this order, each aligned to `align`.
static std::string make_sarc(const std::vector<std::pair<std::string, std::string>>& files, size_t align) {
    auto put16 = [](std::string& b, uint16_t v) { b += char(v & 0xFF), b += char(v >> 8); };
    auto put32 = [&](std::string& b, uint32_t v) { put16(b, uint16_t(v & 0xFFFF)), put16(b, uint16_t(v >> 16)); };
    std::string names, nodes, data;
    for (auto& [name, bytes] : files) {
        uint32_t hash = 0;
        for (char ch : name) hash = hash * 0x65 + uint32_t(int8_t(ch));
        while (data.size() % align) data += '\0';
        put32(nodes, hash);
        put32(nodes, 0x01000000u | uint32_t(names.size() / 4));
        put32(nodes, uint32_t(data.size()));
        data += bytes;
        put32(nodes, uint32_t(data.size()));
        names += name;
        names += '\0';
        while (names.size() % 4) names += '\0';
    }
    std::string head = "SARC";
    put16(head, 0x14), put16(head, 0xFEFF), put32(head, 0), put32(head, 0), put16(head, 0x100), put16(head, 0);
    head += "SFAT";
    put16(head, 0xC), put16(head, uint16_t(files.size())), put32(head, 0x65);
    head += nodes;
    head += "SFNT";
    put16(head, 8), put16(head, 0);
    head += names;
    while (head.size() % align) head += '\0';
    std::string out = head + data;
    for (int k = 0; k < 4; k++) out[8 + k] = char(out.size() >> (8 * k)), out[12 + k] = char(head.size() >> (8 * k));
    return out;
}

static nookkit::BymlNode num(float f) {
    nookkit::BymlNode n;
    n.kind = nookkit::BymlNode::Float, n.f = f;
    return n;
}

// The player's parameters as a test makes them up: the jump's reach over water, two values around it, a nested
// dictionary that has the key too, and an array.
static nookkit::BymlNode player_params(float water, float walk, nookkit::BymlNode::Kind kind = nookkit::BymlNode::Float) {
    using nookkit::BymlNode;
    BymlNode root, sub, arr;
    root.kind = BymlNode::Dict, sub.kind = BymlNode::Dict, arr.kind = BymlNode::Array;
    BymlNode w = num(water);
    if (kind == BymlNode::Int) w.kind = BymlNode::Int, w.num = int64_t(water);
    if (kind == BymlNode::String) w.kind = BymlNode::String, w.str = "far";
    root.dict["mJumpValleyMaxDist"] = num(2.0f);
    root.dict["mJumpValleyMaxDist_Water"] = w;
    root.dict["mWalkSpeed"] = num(walk);
    sub.dict["mJumpValleyMaxDist_Water"] = w;
    arr.arr = {num(1.0f), sub};
    root.dict["Phases"] = arr;
    return root;
}

static int selftest() {
    using nookkit::BymlNode;
    const char* const kFile = "Actor/PlayerActor.byml";
    const char* const kKey = "mJumpValleyMaxDist_Water";
    BymlNode other;  // another actor with the same key: never touched
    other.kind = BymlNode::Dict;
    other.dict[kKey] = num(3.0f);
    const std::string other_byml = nookkit::write_byml(other, false, 4);

    // The game's pack, then the 60 FPS SpeedFix's (the same files, its rescaled values, another layout).
    const std::string original = make_sarc({{"Actor/Other.byml", other_byml},
                                            {kFile, nookkit::write_byml(player_params(3.5f, 1.0f), false, 4)},
                                            {"Param/x.byml", other_byml}},
                                           0x80);
    const std::string speedfix = make_sarc({{"Actor/Other.byml", other_byml},
                                            {kFile, nookkit::write_byml(player_params(3.5f, 0.5f), false, 4)},
                                            {"Param/x.byml", other_byml}},
                                           0x2000);
    for (const std::string* pack : {&original, &speedfix}) {
        const float walk = pack == &original ? 1.0f : 0.5f;
        int changed = 0;
        std::string why;
        const std::string out = nookkit::set_pack_number(*pack, kFile, kKey, 100.0, &changed, &why);
        CHECK(changed == 2 && why == kFile && out.size() == pack->size());
        // Exactly the file the parameters would be written as with 100, the rest of the pack as it was.
        CHECK(nookkit::sarc_file(out, kFile) == nookkit::write_byml(player_params(100.0f, walk), false, 4));
        CHECK(nookkit::sarc_file(out, "Actor/Other.byml") == other_byml);
        CHECK(nookkit::sarc_file(out, "Param/x.byml") == other_byml);
        size_t differ = 0;
        for (size_t k = 0; k < out.size(); k++) differ += out[k] != (*pack)[k];
        CHECK(differ > 0 && differ <= 8);
        // Twice is the same as once.
        int again = 0;
        CHECK(nookkit::set_pack_number(out, kFile, kKey, 100.0, &again, &why) == out && again == 2);
    }

    // Big endian, an older version, an integer value, another folder.
    {
        int changed = 0;
        std::string why;
        std::string pack = make_sarc({{kFile, nookkit::write_byml(player_params(3.5f, 1.0f), true, 2)}}, 4);
        std::string out = nookkit::set_pack_number(pack, kFile, kKey, 100.0, &changed, &why);
        CHECK(changed == 2 && nookkit::sarc_file(out, kFile) == nookkit::write_byml(player_params(100.0f, 1.0f), true, 2));
        pack = make_sarc({{kFile, nookkit::write_byml(player_params(3.0f, 1.0f, BymlNode::Int), false, 4)}}, 4);
        out = nookkit::set_pack_number(pack, kFile, kKey, 100.0, &changed, &why);
        CHECK(changed == 2 &&
              nookkit::sarc_file(out, kFile) == nookkit::write_byml(player_params(100.0f, 1.0f, BymlNode::Int), false, 4));
        pack = make_sarc({{"Param/Actor/PlayerActor.byml", nookkit::write_byml(player_params(3.5f, 1.0f), false, 4)}}, 4);
        out = nookkit::set_pack_number(pack, kFile, kKey, 100.0, &changed, &why);
        CHECK(changed == 2 && why == "Param/Actor/PlayerActor.byml");
    }

    // What it leaves alone, and says why: no such file, two candidates, no such key, a value that is no number.
    {
        int changed = 7;
        std::string why;
        const std::string params = nookkit::write_byml(player_params(3.5f, 1.0f), false, 4);
        CHECK(nookkit::set_pack_number(make_sarc({{"Actor/Other.byml", other_byml}}, 4), kFile, kKey, 100.0, &changed,
                                       &why).empty() &&
              changed == 0 && why == "no Actor/PlayerActor.byml in it");
        CHECK(nookkit::set_pack_number(make_sarc({{"A/PlayerActor.byml", params}, {"B/PlayerActor.byml", params}}, 4),
                                       kFile, kKey, 100.0, &changed, &why).empty());
        BymlNode none = player_params(3.5f, 1.0f);
        none.dict.erase(kKey);
        none.dict["Phases"].arr[1].dict.erase(kKey);
        CHECK(nookkit::set_pack_number(make_sarc({{kFile, nookkit::write_byml(none, false, 4)}}, 4), kFile, kKey, 100.0,
                                       &changed, &why).empty() &&
              why == std::string(kFile) + ": the key is not there");
        CHECK(nookkit::set_pack_number(make_sarc({{kFile, nookkit::write_byml(player_params(0, 1.0f, BymlNode::String), false, 4)}}, 4),
                                       kFile, kKey, 100.0, &changed, &why).empty() &&
              why == std::string(kFile) + ": the key's values are not numbers");
        CHECK(nookkit::set_pack_number("not a pack", kFile, kKey, 100.0, &changed, &why).empty());
        // Cut short anywhere: read as far as it goes, never past its end.
        for (size_t n = 0; n < params.size(); n++) {
            std::string cut = params.substr(0, n);
            nookkit::set_byml_number(cut, kKey, 100.0);
            CHECK(cut.size() == n);
        }
    }
    std::printf(failures ? "%d failures\n" : "nookkit selftest: ok\n", failures);
    return failures != 0;
}

int main(int argc, char** argv) {
    if (argc >= 2 && std::string(argv[1]) == "--selftest") return selftest();
    if (argc < 2) {
        std::printf("usage: nookkit_test <romfs> [<bcsv> <byml>]\n"
                    "       nookkit_test --selftest\n"
                    "       nookkit_test --verify <romfs> <NookKit folder> <binary mod romfs>\n");
        return 2;
    }
    if (std::string(argv[1]) == "--verify" && argc >= 5) return verify(argv[2], argv[3], argv[4]);
    g_root = argv[1];

    for (const char* a : {"Dialog", "LayoutMsg", "Mail", "String", "System", "TalkFtr", "TalkObj", "TalkSys", "Tutorials"}) {
        std::string zs = read_game_file(std::string("Message/") + a + "_USen.sarc.zs");
        int bad = nookkit::roundtrip_failures(zs);
        if (bad) std::printf("%s: %d msbt don't round-trip\n", a, bad);
        CHECK(bad == 0);
    }

    nookkit::Patches p;
    std::string err;
    CHECK(p.add("version.json", R"([{ "file": "Version", "archive": "LayoutMsg", "messages": [
        { "label": "0001", "text": { "default": "NookKit + Ver.", "EUru": "NookKit + Вер." } },
        { "label": "Brand_New", "text": { "default": "{{Color index=3}}Hi{{{{" }, "attributes": { "like": "0001" } } ] }])",
                &err));
    CHECK(err.empty());
    CHECK(!p.add("bad.json", R"({"file":"F","messages":[{"label":"L","text":{"USen":"{{Nope}}"}}]})", &err));
    CHECK(!p.add("bad.json", R"({"file":"F","extra":1,"messages":[]})", &err));
    CHECK(!p.add("bad.json", R"({"file":"F","messages":[{"label":"L","text":{},"attributes":{"hex":"zz"}}]})", &err));
    CHECK(p.count() == 2);

    std::map<std::string, const nookkit::FilePatch*> files{{"Version", &p.files["Version"]}};
    for (const char* locale : {"USen", "EUru"}) {
        std::string zs = read_game_file(std::string("Message/LayoutMsg_") + locale + ".sarc.zs");
        int n = 0;
        size_t before = 0, after = 0;
        std::string out = nookkit::patch_archive(zs, locale, files, &n, &before, &after);
        CHECK(!out.empty() && n == 2 && after >= before);
        std::u16string want = locale[0] == 'E' ? u"NookKit + Вер." : u"NookKit + Ver.";
        want += char16_t(0);
        CHECK(nookkit::message_text(out, "Version", "0001") == want);
        CHECK((nookkit::message_text(out, "Version", "Brand_New") == std::u16string{0x0E, 0, 3, 2, 3, u'H', u'i', u'{', u'{', 0}));
        CHECK(nookkit::roundtrip_failures(out) == 0);
    }

    // Bcsv: a row replaced by its UniqueID, one added and patched again; hashes, a negative number, a float.
    nookkit::BcsvPatches b;
    CHECK(b.add("bcsv.json", R"([{ "file": "NmlNpcParam", "rows": [
  { "UniqueID u16": 1, "Label string8": "zzz01", "0xA54F92FD": { "mmh3": "WS" } },
  { "UniqueID u16": 60000, "Label string8": "new01", "0xA54F92FD": { "crc32": "Normal" }, "0xE2EFE82D": -5 },
  { "UniqueID u16": 60000, "Label string8": "new02", "0x5EF86F1F": 1.5 }
] }])", &err));
    CHECK(!b.add("bad.json", R"({"file":"T","rows":[{"B":"q"}]})", &err));
    CHECK(!b.add("bad.json", R"({"file":"T","rows":[{"A":5000000000}]})", &err));
    int replaced = 0, added = 0;
    std::string table = b.apply("NmlNpcParam", read_game_file("Bcsv/NmlNpcParam.bcsv"), &replaced, &added);
    if (replaced != 2 || added != 1) std::printf("bcsv: %d replaced, %d added\n", replaced, added);
    CHECK(replaced == 2 && added == 1);
    // Pack: a whole BYML replaced, in the original's byte order and version.
    nookkit::PackPatches pk;
    CHECK(pk.add("pack.json", R"({ "file": "Param/NpcHouse/duk07.byml", "archive": "StaticParam",
  "data": { "b": [1, 2.5, "x", true, null, 5000000000, -3, { "z": "y", "a": [] }], "a": "hello", "c": 1e3, "s": "x" } })",
                 &err));
    CHECK(!pk.add("bad.json", R"({ "file": "a", "archive": "b", "data": {"k": 1, "k": 2} })", &err));
    int packed = 0;
    std::string pack = pk.apply("StaticParam", read_game_file("Pack/StaticParam.pack"), &packed);
    CHECK(packed == 1);
    std::string byml = nookkit::sarc_file(pack, "Param/NpcHouse/duk07.byml");
    CHECK(byml.compare(0, 4, std::string("YB\4\0", 4)) == 0);
    // NookKit's own output for the same patches (nookkit-formats), when given: byte for byte.
    if (argc >= 4) {
        CHECK(table == read_file(argv[2]));
        CHECK(byml == read_file(argv[3]));
    }
    resource_sizes(g_root);

    std::printf(failures ? "%d failures\n" : "ok\n", failures);
    return failures != 0;
}
