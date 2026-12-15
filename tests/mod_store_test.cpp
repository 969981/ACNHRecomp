// The Mod Store's index and checks (launcher/mod_store.h): reading index.json, refusing entries the launcher can't
// trust, checking a downloaded zip against its entry, and the marker of an installed mod.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include "mod_store.h"
#include "sha256.h"

namespace fs = std::filesystem;
using namespace launcher::store;

static int g_failed = 0;
#define CHECK(...)                                                                                  \
    do {                                                                                            \
        if (!(__VA_ARGS__)) std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #__VA_ARGS__), g_failed++; \
    } while (0)

static std::string sha(const std::string& s) {
    nx::Sha256 h;
    h.update(s.data(), s.size());
    return h.hex();
}

static uint32_t crc32(const std::string& s) {
    uint32_t c = 0xFFFFFFFF;
    for (unsigned char b : s) {
        c ^= b;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

// A stored zip, as the store's publish workflow makes them.
static std::string make_zip(const std::vector<std::pair<std::string, std::string>>& files, uint16_t method = 0) {
    std::string out, cd;
    auto put16 = [](std::string& b, uint16_t v) { b += char(v & 0xFF), b += char(v >> 8); };
    auto put32 = [&](std::string& b, uint32_t v) { put16(b, uint16_t(v)), put16(b, uint16_t(v >> 16)); };
    for (const auto& [name, data] : files) {
        const uint32_t at = uint32_t(out.size()), crc = crc32(data);
        put32(out, 0x04034b50), put16(out, 20), put16(out, 0), put16(out, method), put16(out, 0), put16(out, 0x21);
        put32(out, crc), put32(out, uint32_t(data.size())), put32(out, uint32_t(data.size()));
        put16(out, uint16_t(name.size())), put16(out, 0);
        out += name + data;
        put32(cd, 0x02014b50), put16(cd, 0x031e), put16(cd, 20), put16(cd, 0), put16(cd, method), put16(cd, 0);
        put16(cd, 0x21), put32(cd, crc), put32(cd, uint32_t(data.size())), put32(cd, uint32_t(data.size()));
        put16(cd, uint16_t(name.size())), put16(cd, 0), put16(cd, 0), put16(cd, 0), put16(cd, 0);
        put32(cd, 0644u << 16), put32(cd, at);
        cd += name;
    }
    const uint32_t cd_at = uint32_t(out.size());
    out += cd;
    put32(out, 0x06054b50), put16(out, 0), put16(out, 0), put16(out, uint16_t(files.size()));
    put16(out, uint16_t(files.size())), put32(out, uint32_t(cd.size())), put32(out, cd_at), put16(out, 0);
    return out;
}

static void write(const fs::path& p, const std::string& data) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << data;
}

const char* kUrl = "https://nycolazs.github.io/ProjectDodo-Mods/index.json";
const std::string kPatch = R"({"file":"Version","archive":"LayoutMsg","messages":[{"label":"0001","text":{"default":"Hi"}}]})";

// One index entry as JSON, with fields to replace ("key" -> raw JSON value).
static std::string entry_json(const std::string& zip_sha, size_t zip_size,
                              const std::vector<std::pair<std::string, std::string>>& over = {}) {
    std::vector<std::pair<std::string, std::string>> f = {
        {"id", R"("cozy-greetings")"},
        {"name", R"("Cozy greetings \u00e9\ud83d\ude00")"},
        {"author", R"({"github": "alice", "name": "Alice"})"},
        {"version", R"("1.2.0")"},
        {"description", R"("Friendlier greetings.")"},
        {"tags", R"(["text", "villagers"])"},
        {"kind", R"("nookkit")"},
        {"game_version", R"("3.0.3")"},
        {"min_dodo_version", R"("0.12.0")"},
        {"license", R"("CC-BY-4.0")"},
        {"files", "[{\"path\": \"NookKit/Message/a.json\", \"sha256\": \"" + sha(kPatch) + "\"}]"},
        {"downloads", "1234"},
        {"likes", "56"},
        {"issue_url", R"("https://github.com/Nycolazs/ProjectDodo-Mods/issues/3")"},
        {"zip_url", R"("https://github.com/Nycolazs/ProjectDodo-Mods/releases/download/cozy-greetings-v1.2.0/cozy-greetings-1.2.0.zip")"},
        {"zip_sha256", "\"" + zip_sha + "\""},
        {"zip_size", std::to_string(zip_size)},
        {"updated_at", R"("2026-12-14T10:00:00Z")"},
        {"thumbnail_url", R"("https://nycolazs.github.io/ProjectDodo-Mods/thumbs/cozy-greetings-1.2.0.png")"},
    };
    for (const auto& [k, v] : over) {
        bool found = false;
        for (auto& [fk, fv] : f)
            if (fk == k) fv = v, found = true;
        if (!found) f.emplace_back(k, v);
    }
    std::string out = "{";
    for (const auto& [k, v] : f) {
        if (v == "DROP") continue;
        out += (out.size() > 1 ? ", " : "") + ("\"" + k + "\": " + v);
    }
    return out + "}";
}

static std::string index_json(const std::vector<std::string>& entries, int format = 1) {
    std::string out = "{\"format\": " + std::to_string(format) + ", \"generated_at\": \"2026-12-15T08:00:00Z\", \"mods\": [";
    for (size_t i = 0; i < entries.size(); i++) out += (i ? ", " : "") + entries[i];
    return out + "]}";
}

// The entry's problem, through parse_index: "" when accepted.
static std::string refused(const std::string& entry, const std::string& url = kUrl) {
    Index idx;
    std::string err;
    if (!parse_index(index_json({entry}), url, idx, &err)) return "index: " + err;
    return idx.refused.empty() ? "" : idx.refused[0];
}

int main() {
    const fs::path tmp = fs::temp_directory_path() / ("mod_store_test_" + std::to_string(std::random_device{}()));
    fs::create_directories(tmp);
    const std::string zip = make_zip({{"cozy-greetings/mod.json", "{}"}, {"cozy-greetings/NookKit/Message/a.json", kPatch}});
    const std::string good = entry_json(sha(zip), zip.size());

    // ---- reading the index ----
    {
        Index idx;
        std::string err;
        CHECK(parse_index(index_json({good}), kUrl, idx, &err));
        CHECK(idx.mods.size() == 1 && idx.refused.empty());
        const Entry& e = idx.mods[0];
        CHECK(e.id == "cozy-greetings" && e.author_login == "alice" && e.author_name == "Alice");
        CHECK(e.name == "Cozy greetings \xc3\xa9\xf0\x9f\x98\x80");  // \u escapes and a surrogate pair
        CHECK(e.likes == 56 && e.downloads == 1234 && e.zip_size == zip.size() && e.tags.size() == 2);
        CHECK(e.files.size() == 1 && e.files[0].path == "NookKit/Message/a.json");
        CHECK(e.installable());
        CHECK(idx.generated_at == "2026-12-15T08:00:00Z");
        // not an index this launcher reads
        CHECK(!parse_index("{nope", kUrl, idx, &err));
        CHECK(!parse_index("[]", kUrl, idx, &err));
        CHECK(!parse_index(index_json({good}, 2), kUrl, idx, &err));
        CHECK(!parse_index(index_json({good}) + "x", kUrl, idx, &err));
        CHECK(!parse_index(std::string(40, '[') + std::string(40, ']'), kUrl, idx, &err));  // too deep
        // the same id twice: the first one only
        CHECK(parse_index(index_json({good, good}), kUrl, idx, &err) && idx.mods.size() == 1 && idx.refused.size() == 1);
    }

    // ---- refusing entries ----
    CHECK(refused(good).empty());
    auto files = [](const std::string& path, const std::string& hash) {
        return "[{\"path\": \"" + path + "\", \"sha256\": \"" + hash + "\"}]";
    };
    const std::string h = sha(kPatch);
    // bad hashes
    CHECK(!refused(entry_json("abc", zip.size())).empty());
    CHECK(!refused(entry_json(std::string(64, 'G'), zip.size())).empty());
    CHECK(!refused(entry_json(sha(zip), zip.size(), {{"files", files("NookKit/Message/a.json", "00")}})).empty());
    // ".." and other paths that lead out of the mod's folder
    for (const char* p : {"../evil.json", "NookKit/../../x.json", "/etc/passwd.json", "C:/x.json", "a\\\\b.json",
                          ".hidden.json", "NookKit//a.json", "NookKit/./a.json"})
        CHECK(!refused(entry_json(sha(zip), zip.size(), {{"files", files(p, h)}})).empty());
    // oversized zips, and none
    CHECK(!refused(entry_json(sha(zip), size_t(kMaxZipBytes) + 1)).empty());
    CHECK(!refused(entry_json(sha(zip), 0)).empty());
    // game files, programs and archives
    for (const char* p : {"romfs/Message/a.sarc.zs", "NookKit/Pack/StaticParam.pack", "x/Model.bfres", "x/tex.bntx",
                          "x/table.bcsv", "x/param.byml", "exefs/main.nso", "x/prod.keys", "x/run.exe", "x/a.dll",
                          "x/a.sh", "x/a.lua", "x/b.zip", "x/a.json.zs", "x/NOTES.BFRES"})
        CHECK(!refused(entry_json(sha(zip), zip.size(), {{"files", files(p, h)}})).empty());
    CHECK(!refused(entry_json(sha(zip), zip.size(), {{"files", files("x/a.dat", h)}})).empty());  // not a store type
    // zips and pictures from elsewhere
    for (const char* u : {R"("http://github.com/Nycolazs/ProjectDodo-Mods/releases/download/t/a.zip")",
                          R"("https://evil.example/releases/download/t/a.zip")",
                          R"("https://github.com@evil.example/releases/download/t/a.zip")",
                          R"("https://github.com/evil/repo/releases/download/t/a.zip")",
                          R"("https://github.com/Nycolazs/ProjectDodo-Mods/releases/download/../../x.zip")",
                          R"("https://github.com/Nycolazs/ProjectDodo-Mods/releases/download/t/%2e%2e/a.zip")",
                          R"("file:///tmp/a.zip")", R"("")"})
        CHECK(!refused(entry_json(sha(zip), zip.size(), {{"zip_url", u}})).empty());
    for (const char* u : {R"("https://evil.example/x.png")", R"("https://nycolazs.github.io@evil.example/x.png")",
                          R"("https://nycolazs.github.io/ProjectDodo-Mods/thumbs/x.gif")"})
        CHECK(!refused(entry_json(sha(zip), zip.size(), {{"thumbnail_url", u}})).empty());
    // other fields
    CHECK(!refused(entry_json(sha(zip), zip.size(), {{"id", R"("Bad Id")"}})).empty());
    CHECK(!refused(entry_json(sha(zip), zip.size(), {{"version", R"("1.2")"}})).empty());
    CHECK(!refused(entry_json(sha(zip), zip.size(), {{"kind", R"("romfs")"}})).empty());
    CHECK(!refused(entry_json(sha(zip), zip.size(), {{"author", R"({"github": "-x", "name": "x"})"}})).empty());
    CHECK(!refused(entry_json(sha(zip), zip.size(), {{"kind", R"("link")"}})).empty());  // a link mod needs its link
    CHECK(refused(entry_json(sha(zip), zip.size(), {{"kind", R"("link")"}, {"external_url", R"("https://gamebanana.com/mods/1")"}}))
              .empty());
    CHECK(refused(entry_json(sha(zip), zip.size(), {{"thumbnail_url", R"("")"}})).empty());
    // an index on disk (tests, screenshots): zips on disk too, and only then
    CHECK(refused(entry_json(sha(zip), zip.size(), {{"zip_url", R"("file:///tmp/a.zip")"}, {"thumbnail_url", R"("")"}}),
                  "file:///tmp/index.json")
              .empty());
    CHECK(!refused(good, "file:///tmp/index.json").empty());
    // addresses opened in the browser: https only, else dropped
    {
        Index idx;
        parse_index(index_json({entry_json(sha(zip), zip.size(), {{"issue_url", R"x("javascript:alert(1)")x"}})}), kUrl, idx);
        CHECK(idx.mods.size() == 1 && idx.mods[0].issue_url.empty());
    }

    // ---- the downloaded zip ----
    Index idx;
    parse_index(index_json({good}), kUrl, idx);
    const Entry e = idx.mods.at(0);
    const fs::path zp = tmp / "Cozy greetings.zip";
    write(zp, zip);
    CHECK(file_sha256(zp.string()) == sha(zip));
    CHECK(verify_zip(zp.string(), e).empty());
    {
        Entry bad = e;
        bad.zip_sha256 = std::string(64, '0');  // another file than the store's
        CHECK(!verify_zip(zp.string(), bad).empty());
        bad = e;
        bad.zip_size = zip.size() + 1;
        CHECK(!verify_zip(zp.string(), bad).empty());
    }
    // zips that match their (tampered) entry's size and SHA-256 but not what is in them
    auto with_zip = [&](const std::string& z) {
        Entry x = e;
        x.zip_sha256 = sha(z), x.zip_size = z.size();
        write(tmp / "t.zip", z);
        return verify_zip((tmp / "t.zip").string(), x);
    };
    CHECK(with_zip(make_zip({{"cozy-greetings/mod.json", "{}"}, {"cozy-greetings/NookKit/Message/a.json", kPatch}})).empty());
    CHECK(!with_zip(make_zip({{"cozy-greetings/NookKit/Message/a.json", kPatch + " "}})).empty());  // another file
    CHECK(!with_zip(make_zip({{"cozy-greetings/mod.json", "{}"}})).empty());                          // a file missing
    CHECK(!with_zip(make_zip({{"cozy-greetings/NookKit/Message/a.json", kPatch},
                              {"cozy-greetings/NookKit/Message/b.json", kPatch}})).empty());  // one more
    CHECK(!with_zip(make_zip({{"cozy-greetings/NookKit/Message/a.json", kPatch}, {"other/x.json", "{}"}})).empty());
    CHECK(!with_zip(make_zip({{"cozy-greetings/NookKit/Message/a.json", kPatch},
                              {"cozy-greetings/../../evil.json", "{}"}})).empty());
    CHECK(!with_zip(make_zip({{"cozy-greetings/NookKit/Message/a.json", kPatch},
                              {"cozy-greetings/romfs/a.sarc", "SARC"}})).empty());
    CHECK(!with_zip(make_zip({{"cozy-greetings/NookKit/Message/a.json", kPatch}}, 8)).empty());  // compressed
    CHECK(!with_zip("not a zip at all").empty());

    // ---- versions ----
    int v[3];
    CHECK(parse_version("v1.1.0", v) && v[0] == 1 && v[1] == 1 && v[2] == 0);
    CHECK(parse_version("v0.12.1-5-gabcdef", v) && v[2] == 1);
    CHECK(!parse_version("dev", v) && !parse_version("1.2", v) && !parse_version("1.2.3.4", v));
    CHECK(compare_versions("1.0.10", "1.0.9") > 0 && compare_versions("0.12.0", "v0.12.0") == 0);
    CHECK(compare_versions("1.0.0", "2.0.0") < 0 && compare_versions("dev", "0.0.1") < 0);

    // ---- installed mods ----
    {
        Installed m;
        CHECK(parse_marker(marker_text(e), m) && m.store_id == "cozy-greetings" && m.version == "1.2.0" && m.sha256 == e.zip_sha256);
        CHECK(!parse_marker("store_id=../x\nversion=1.0.0\n", m));
        const fs::path root = tmp / "data";
        write(root / "mods" / "Cozy greetings" / kMarkerName, marker_text(e));
        write(root / "mods" / "Cozy greetings" / "romfs" / "NookKit" / "Message" / "a.json", kPatch);
        write(root / "mods" / "other" / "romfs" / "x.txt", "x");
        write(root / "mods" / "broken" / kMarkerName, "nonsense");
        auto all = installed_mods(root.string());
        CHECK(all.size() == 1 && all.count("cozy-greetings") && all["cozy-greetings"].local_id == "Cozy greetings");
    }

    std::error_code ec;
    fs::remove_all(tmp, ec);
    std::printf(g_failed ? "%d failures\n" : "ok\n", g_failed);
    return g_failed != 0;
}
