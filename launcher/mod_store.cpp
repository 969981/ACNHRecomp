// The Mod Store's index and checks (mod_store.h): no ImGui, no network, so tests/mod_store_test.cpp runs them.
#include "mod_store.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string_view>

#include "sha256.h"

namespace launcher::store {

namespace {

namespace fs = std::filesystem;

fs::path u8path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }

// ---- a small JSON reader: what index.json needs ----------------------------------------------------------------

struct JsonMember;

struct Json {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Json> arr;
    // Not std::pair<std::string, Json>: libstdc++ wants a pair's types complete, and Json is not yet (nookkit.cpp).
    std::vector<JsonMember> obj;
    const Json* get(std::string_view key) const;
    std::string text(std::string_view key) const {
        const Json* v = get(key);
        return v && v->kind == String ? v->str : std::string();
    }
    int64_t integer(std::string_view key) const {
        const Json* v = get(key);
        return v && v->kind == Number && v->num >= 0 && v->num < 9e15 ? int64_t(v->num) : 0;
    }
};

struct JsonMember {
    std::string first;
    Json second;
};

const Json* Json::get(std::string_view key) const {
    for (const JsonMember& m : obj)
        if (m.first == key) return &m.second;
    return nullptr;
}

struct Parser {
    std::string_view s;
    size_t i = 0;
    std::string error;

    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
    }
    bool fail(const char* why) {
        if (error.empty()) error = std::string(why) + " at byte " + std::to_string(i);
        return false;
    }
    static void put_utf8(std::string& out, uint32_t c) {
        if (c < 0x80) out += char(c);
        else if (c < 0x800) out += char(0xC0 | c >> 6), out += char(0x80 | (c & 0x3F));
        else if (c < 0x10000) out += char(0xE0 | c >> 12), out += char(0x80 | (c >> 6 & 0x3F)), out += char(0x80 | (c & 0x3F));
        else
            out += char(0xF0 | c >> 18), out += char(0x80 | (c >> 12 & 0x3F)), out += char(0x80 | (c >> 6 & 0x3F)),
                out += char(0x80 | (c & 0x3F));
    }
    bool hex4(uint32_t& v) {
        if (i + 4 > s.size()) return fail("a short \\u escape");
        v = 0;
        for (int k = 0; k < 4; k++) {
            char c = s[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
            else if (c >= 'a' && c <= 'f') v |= uint32_t(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= uint32_t(c - 'A' + 10);
            else return fail("a bad \\u escape");
        }
        return true;
    }
    bool string(std::string& out) {
        if (s[i] != '"') return fail("expected a string");
        i++;
        while (i < s.size() && s[i] != '"') {
            unsigned char c = static_cast<unsigned char>(s[i]);
            if (c < 0x20) return fail("a control character in a string");
            if (c != '\\') {
                out += char(c), i++;
                continue;
            }
            if (++i >= s.size()) break;
            char e = s[i++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    uint32_t c1;
                    if (!hex4(c1)) return false;
                    if (c1 >= 0xD800 && c1 < 0xDC00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        i += 2;
                        uint32_t c2;
                        if (!hex4(c2)) return false;
                        if (c2 < 0xDC00 || c2 > 0xDFFF) return fail("a lone surrogate");
                        c1 = 0x10000 + ((c1 - 0xD800) << 10) + (c2 - 0xDC00);
                    } else if (c1 >= 0xD800 && c1 < 0xE000) {
                        return fail("a lone surrogate");
                    }
                    put_utf8(out, c1);
                    break;
                }
                default: return fail("a bad escape");
            }
        }
        if (i >= s.size()) return fail("an unterminated string");
        i++;
        return true;
    }
    bool value(Json& v, int depth = 0) {
        if (depth > 32) return fail("nested too deep");
        ws();
        if (i >= s.size()) return fail("unexpected end");
        char c = s[i];
        if (c == '"') return v.kind = Json::String, string(v.str);
        if (c == '{') {
            v.kind = Json::Object;
            i++, ws();
            if (i < s.size() && s[i] == '}') return i++, true;
            for (;;) {
                ws();
                std::string key;
                if (i >= s.size() || !string(key)) return fail("expected a key");
                ws();
                if (i >= s.size() || s[i] != ':') return fail("expected ':'");
                i++;
                v.obj.push_back(JsonMember{std::move(key), Json{}});
                if (!value(v.obj.back().second, depth + 1)) return false;
                ws();
                if (i < s.size() && s[i] == ',') { i++; continue; }
                if (i < s.size() && s[i] == '}') return i++, true;
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            v.kind = Json::Array;
            i++, ws();
            if (i < s.size() && s[i] == ']') return i++, true;
            for (;;) {
                v.arr.emplace_back();
                if (!value(v.arr.back(), depth + 1)) return false;
                ws();
                if (i < s.size() && s[i] == ',') { i++; continue; }
                if (i < s.size() && s[i] == ']') return i++, true;
                return fail("expected ',' or ']'");
            }
        }
        for (const char* lit : {"true", "false", "null"}) {
            size_t n = std::strlen(lit);
            if (s.substr(i, n) == lit) {
                i += n;
                v.kind = lit[0] == 'n' ? Json::Null : Json::Bool;
                v.b = lit[0] == 't';
                return true;
            }
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = i;
            if (s[i] == '-') i++;
            while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.' || s[i] == 'e' ||
                                    s[i] == 'E' || s[i] == '+' || s[i] == '-'))
                i++;
            std::string num(s.substr(start, i - start));
            char* end = nullptr;
            v.kind = Json::Number;
            v.num = std::strtod(num.c_str(), &end);
            if (!end || *end) return fail("a bad number");
            return true;
        }
        return fail("unexpected character");
    }
};

bool is_hex64(const std::string& s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool valid_store_id(const std::string& id) {
    if (id.size() < 3 || id.size() > 48 || id.front() == '-' || id.back() == '-') return false;
    return std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

bool valid_login(const std::string& s) {
    if (s.empty() || s.size() > 39 || s.front() == '-' || s.back() == '-') return false;
    return std::all_of(s.begin(), s.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-'; });
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool starts_with(const std::string& s, std::string_view p) { return s.size() >= p.size() && std::string_view(s).substr(0, p.size()) == p; }
bool ends_with(const std::string& s, std::string_view p) {
    return s.size() >= p.size() && std::string_view(s).substr(s.size() - p.size()) == p;
}

// "scheme://host/": what an address's origin is, "" when it has none.
std::string origin(const std::string& url) {
    size_t sep = url.find("://");
    if (sep == std::string::npos) return "";
    if (starts_with(url, "file://")) return "file://";
    size_t slash = url.find('/', sep + 3);
    return slash == std::string::npos ? "" : url.substr(0, slash + 1);
}

// An address with nothing that could lead out of where it seems to point: no "..", no %-escapes, no backslash,
// no spaces or quotes.
bool plain_url(const std::string& url) {
    if (url.find("..") != std::string::npos) return false;
    for (char c : url)
        if (c == '%' || c == '\\' || c == '"' || c == '\'' || c == '<' || c == '>' || static_cast<unsigned char>(c) <= ' ')
            return false;
    return true;
}

bool https_url(const std::string& url) { return starts_with(url, "https://") && url.size() > 8 && plain_url(url); }

// The repository a GitHub Pages index belongs to: https://<owner>.github.io/<name>/... gives "<owner>/<name>/"
// (lowercase); "" for an index elsewhere.
std::string pages_repo(const std::string& index_url) {
    const std::string u = lower(index_url);
    if (!starts_with(u, "https://")) return "";
    const size_t host_end = u.find('/', 8);
    if (host_end == std::string::npos) return "";
    const std::string host = u.substr(8, host_end - 8);
    const std::string suffix = ".github.io";
    if (host.size() <= suffix.size() || !ends_with(host, suffix)) return "";
    const size_t name_end = u.find('/', host_end + 1);
    if (name_end == std::string::npos || name_end == host_end + 1) return "";
    return host.substr(0, host.size() - suffix.size()) + "/" + u.substr(host_end + 1, name_end - host_end);
}

const char* const kForbidden[] = {
    // the game's own formats, dumps and keys
    ".nsp", ".xci", ".nca", ".nso", ".nro", ".npdm", ".keys", ".tik", ".cert", ".bin", ".bfsha", ".bntx", ".szs", ".zs",
    ".sarc", ".bfres", ".bcsv", ".byml", ".byaml", ".msbt", ".msbp", ".bflyt", ".bflan", ".bflim", ".bfstm", ".bfwav",
    ".bars", ".bwav", ".bfevfl", ".bfarc", ".pack", ".rstb", ".srsizetable", ".aamp", ".bnsh", ".ptcl", ".esetlist",
    ".ips", ".pchtxt", ".spv",
    // programs and scripts other than Luau
    ".exe", ".dll", ".so", ".dylib", ".elf", ".com", ".scr", ".msi", ".bat", ".cmd", ".ps1", ".vbs", ".sh", ".bash",
    ".zsh", ".py", ".pyc", ".js", ".mjs", ".ts", ".lua", ".jar", ".class", ".apk", ".app", ".appimage", ".deb", ".rpm",
    ".wasm", ".php", ".pl", ".rb", ".kip",
    // archives
    ".zip", ".7z", ".rar", ".tar", ".gz", ".xz", ".bz2", ".zst", ".lz4", ".cab", ".iso"};

const char* const kAllowedExt[] = {".json", ".luau", ".txt", ".md", ".ini", ".toml", ".yaml", ".yml", ".cfg", ".png", ".jpg"};

uint16_t rd16(const unsigned char* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t rd32(const unsigned char* p) { return uint32_t(rd16(p)) | uint32_t(rd16(p + 2)) << 16; }

std::string read_file(const fs::path& p, uint64_t limit) {
    std::ifstream f(p, std::ios::binary);
    std::string s;
    if (!f) return s;
    f.seekg(0, std::ios::end);
    const std::streamoff n = f.tellg();
    if (n < 0 || uint64_t(n) > limit) return s;
    s.resize(size_t(n));
    f.seekg(0);
    f.read(s.data(), n);
    if (f.gcount() != n) s.clear();
    return s;
}

}  // namespace

bool safe_relative_path(const std::string& path) {
    if (path.empty() || path.size() > 200 || path.front() == '/') return false;
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find('/', start);
        if (end == std::string::npos) end = path.size();
        std::string_view part(path.data() + start, end - start);
        if (part.empty() || part == "." || part == ".." || part.front() == '.' || part.front() == '-') return false;
        for (char c : part)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_')) return false;
        start = end + 1;
    }
    return true;
}

bool forbidden_extension(const std::string& path) {
    const std::string name = lower(path.substr(path.rfind('/') == std::string::npos ? 0 : path.rfind('/') + 1));
    for (size_t dot = name.find('.'); dot != std::string::npos; dot = name.find('.', dot + 1)) {
        const size_t next = name.find('.', dot + 1);
        const std::string ext = name.substr(dot, next == std::string::npos ? std::string::npos : next - dot);
        for (const char* f : kForbidden)
            if (ext == f) return true;
    }
    return false;
}

bool parse_version(const std::string& text, int out[3]) {
    std::string t = text;
    if (!t.empty() && (t[0] == 'v' || t[0] == 'V')) t.erase(0, 1);
    t = t.substr(0, t.find('-'));
    int n = 0;
    size_t i = 0;
    for (; n < 3; n++) {
        if (i >= t.size() || !std::isdigit(static_cast<unsigned char>(t[i]))) return false;
        long v = 0;
        while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i])) && v < 1000000) v = v * 10 + (t[i++] - '0');
        out[n] = int(v);
        if (n < 2) {
            if (i >= t.size() || t[i] != '.') return false;
            i++;
        }
    }
    return i == t.size();
}

int compare_versions(const std::string& a, const std::string& b) {
    int x[3], y[3];
    const bool ok_a = parse_version(a, x), ok_b = parse_version(b, y);
    if (!ok_a || !ok_b) return int(ok_a) - int(ok_b);
    for (int k = 0; k < 3; k++)
        if (x[k] != y[k]) return x[k] < y[k] ? -1 : 1;
    return 0;
}

std::string entry_problem(const Entry& e, const std::string& index_url) {
    if (!valid_store_id(e.id)) return "a bad id";
    if (e.name.empty() || e.name.size() > 240) return "a bad name";
    if (!valid_login(e.author_login)) return "a bad author";
    int v[3];
    if (!parse_version(e.version, v) || e.version.find('-') != std::string::npos) return "a bad version";
    if (e.kind != "nookkit" && e.kind != "luau" && e.kind != "config" && e.kind != "link") return "an unknown kind";
    if (!is_hex64(e.zip_sha256)) return "a bad zip SHA-256";
    if (e.zip_size == 0 || e.zip_size > kMaxZipBytes) return "a zip of " + std::to_string(e.zip_size) + " bytes";
    if (e.files.size() > kMaxFiles) return "too many files";
    std::set<std::string> seen;
    for (const File& f : e.files) {
        if (!safe_relative_path(f.path)) return "a bad path: " + f.path;
        if (forbidden_extension(f.path)) return "a file the store never hosts: " + f.path;
        const std::string name = lower(f.path);
        const size_t dot = name.rfind('.');
        const std::string ext = dot == std::string::npos ? "" : name.substr(dot);
        if (std::none_of(std::begin(kAllowedExt), std::end(kAllowedExt), [&](const char* a) { return ext == a; }))
            return "an unexpected file: " + f.path;
        if (!is_hex64(f.sha256)) return "a bad SHA-256 for " + f.path;
        if (!seen.insert(name).second || name == "mod.json") return "a repeated file: " + f.path;
    }
    // The zip: a GitHub Release asset (an index on disk, for tests: a zip on disk).
    const bool local = starts_with(index_url, "file://");
    if (local) {
        if (!starts_with(e.zip_url, "file://") || !plain_url(e.zip_url)) return "a zip outside the test folder";
    } else if (!https_url(e.zip_url) || !starts_with(e.zip_url, "https://github.com/") ||
               e.zip_url.find("/releases/download/") == std::string::npos) {
        return "a zip that isn't on GitHub Releases";
    } else if (const std::string repo = pages_repo(index_url);
               !repo.empty() && !starts_with(lower(e.zip_url), "https://github.com/" + repo + "releases/download/")) {
        return "a zip from another repository";
    }
    if (!e.thumbnail_url.empty()) {
        const std::string t = lower(e.thumbnail_url);
        if (origin(e.thumbnail_url) != origin(index_url) || !plain_url(e.thumbnail_url) ||
            !(ends_with(t, ".png") || ends_with(t, ".jpg")))
            return "a thumbnail from elsewhere";
    }
    if (e.kind == "link" && !https_url(e.external_url)) return "a link mod without an https link";
    return "";
}

bool parse_index(const std::string& json, const std::string& index_url, Index& out, std::string* error) {
    out = Index{};
    Parser p{json};
    Json root;
    if (!p.value(root)) return error ? (*error = p.error, false) : false;
    p.ws();
    if (p.i != json.size()) return error ? (*error = "trailing characters", false) : false;
    if (root.kind != Json::Object) return error ? (*error = "not an object", false) : false;
    const Json* format = root.get("format");
    if (!format || format->kind != Json::Number || format->num != 1)
        return error ? (*error = "an index format this launcher doesn't read", false) : false;
    out.format = 1;
    out.generated_at = root.text("generated_at");
    const Json* mods = root.get("mods");
    if (!mods || mods->kind != Json::Array) return error ? (*error = "no mods list", false) : false;
    std::set<std::string> ids;
    for (const Json& m : mods->arr) {
        if (m.kind != Json::Object) continue;
        Entry e;
        e.id = m.text("id"), e.name = m.text("name"), e.version = m.text("version");
        e.description = m.text("description"), e.kind = m.text("kind"), e.game_version = m.text("game_version");
        e.min_dodo_version = m.text("min_dodo_version"), e.license = m.text("license"), e.homepage = m.text("homepage");
        e.external_url = m.text("external_url"), e.changelog = m.text("changelog");
        if (const Json* a = m.get("author"); a && a->kind == Json::Object)
            e.author_login = a->text("github"), e.author_name = a->text("name");
        if (const Json* t = m.get("tags"); t && t->kind == Json::Array)
            for (const Json& x : t->arr)
                if (x.kind == Json::String && e.tags.size() < 8) e.tags.push_back(x.str);
        bool bad_files = false;
        if (const Json* fl = m.get("files"); fl && fl->kind == Json::Array)
            for (const Json& f : fl->arr) {
                if (f.kind != Json::Object) bad_files = true;
                else e.files.push_back({f.text("path"), f.text("sha256")});
            }
        e.downloads = m.integer("downloads"), e.likes = m.integer("likes"), e.comments = m.integer("comments");
        e.issue_url = m.text("issue_url"), e.release_url = m.text("release_url"), e.zip_url = m.text("zip_url");
        e.zip_sha256 = m.text("zip_sha256"), e.thumbnail_url = m.text("thumbnail_url");
        e.updated_at = m.text("updated_at"), e.created_at = m.text("created_at");
        e.zip_size = uint64_t(m.integer("zip_size"));
        // Addresses the page opens in the browser: https only.
        for (std::string* u : {&e.issue_url, &e.release_url, &e.homepage})
            if (!u->empty() && !https_url(*u)) u->clear();
        std::string why = bad_files ? "a bad files list" : entry_problem(e, index_url);
        if (why.empty() && !ids.insert(e.id).second) why = "listed twice";
        if (!why.empty()) {
            out.refused.push_back((e.id.empty() ? std::string("?") : e.id) + ": " + why);
            continue;
        }
        out.mods.push_back(std::move(e));
    }
    return true;
}

std::string file_sha256(const std::string& path) {
    std::ifstream f(u8path(path), std::ios::binary);
    if (!f) return "";
    nx::Sha256 h;
    std::vector<char> buf(1 << 16);
    while (f) {
        f.read(buf.data(), std::streamsize(buf.size()));
        if (f.gcount() > 0) h.update(buf.data(), size_t(f.gcount()));
    }
    return h.hex();
}

std::string verify_zip(const std::string& zip_path, const Entry& e) {
    std::error_code ec;
    const uint64_t size = fs::file_size(u8path(zip_path), ec);
    if (ec || size != e.zip_size) return "its size isn't the store's";
    const std::string zip = read_file(u8path(zip_path), kMaxZipBytes);
    if (zip.size() != size) return "it can't be read";
    nx::Sha256 whole;
    whole.update(zip.data(), zip.size());
    if (whole.hex() != e.zip_sha256) return "its SHA-256 isn't the store's";
    const auto* z = reinterpret_cast<const unsigned char*>(zip.data());
    // The end of the central directory: the last 22 bytes, or up to a 64 KiB comment before them.
    size_t eocd = std::string::npos;
    for (size_t back = 22; back <= std::min<size_t>(zip.size(), 22 + 65535); back++)
        if (rd32(z + zip.size() - back) == 0x06054b50) {
            eocd = zip.size() - back;
            break;
        }
    if (eocd == std::string::npos) return "it isn't a zip";
    const size_t count = rd16(z + eocd + 10), cd_size = rd32(z + eocd + 12), cd_at = rd32(z + eocd + 16);
    if (count > kMaxFiles + 2 || cd_at > eocd || cd_size > eocd - cd_at) return "its directory is damaged";
    std::map<std::string, std::string> want;
    for (const File& f : e.files) want[f.path] = f.sha256;
    std::set<std::string> found;
    const std::string prefix = e.id + "/";
    size_t at = cd_at;
    for (size_t k = 0; k < count; k++) {
        if (at + 46 > eocd || rd32(z + at) != 0x02014b50) return "its directory is damaged";
        const uint16_t flags = rd16(z + at + 8), method = rd16(z + at + 10);
        const uint32_t csize = rd32(z + at + 20), usize = rd32(z + at + 24);
        const size_t nlen = rd16(z + at + 28), xlen = rd16(z + at + 30), clen = rd16(z + at + 32);
        const size_t local = rd32(z + at + 42);
        if (at + 46 + nlen > eocd) return "its directory is damaged";
        const std::string name(zip.data() + at + 46, nlen);
        at += 46 + nlen + xlen + clen;
        if (!starts_with(name, prefix)) return "it holds a file outside " + prefix;
        const std::string rel = name.substr(prefix.size());
        if (rel.empty() || name.back() == '/') continue;  // a folder
        if (!safe_relative_path(rel) || forbidden_extension(rel)) return "it holds " + name;
        if (flags & 1) return "it is encrypted";
        if (method != 0 || csize != usize) return "it isn't stored as the store makes zips";
        if (local + 30 > zip.size() || rd32(z + local) != 0x04034b50) return "its files are damaged";
        const size_t data = local + 30 + rd16(z + local + 26) + rd16(z + local + 28);
        if (data > zip.size() || usize > zip.size() - data) return "its files are damaged";
        if (!found.insert(rel).second) return "it holds " + name + " twice";
        if (rel == "mod.json") continue;
        auto it = want.find(rel);
        if (it == want.end()) return "it holds " + name + ", which the store doesn't list";
        nx::Sha256 h;
        h.update(zip.data() + data, usize);
        if (h.hex() != it->second) return "the SHA-256 of " + name + " isn't the store's";
    }
    for (const auto& [path, sha] : want)
        if (!found.count(path)) return "it lacks " + path;
    return "";
}

std::string marker_text(const Entry& e) {
    return "# Installed from the Project Dodo Mod Store; the launcher reads this to offer updates.\nstore_id=" + e.id +
           "\nversion=" + e.version + "\nsha256=" + e.zip_sha256 + "\n";
}

bool parse_marker(const std::string& text, Installed& out) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "store_id") out.store_id = v;
        else if (k == "version") out.version = v;
        else if (k == "sha256") out.sha256 = v;
    }
    int ver[3];
    return valid_store_id(out.store_id) && parse_version(out.version, ver);
}

std::map<std::string, Installed> installed_mods(const std::string& data_root) {
    std::map<std::string, Installed> out;
    std::error_code ec;
    for (fs::directory_iterator it(u8path(data_root) / "mods", ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec)) continue;
        Installed m;
        if (!parse_marker(read_file(it->path() / kMarkerName, 4096), m)) continue;
        const auto u = it->path().filename().u8string();
        m.local_id.assign(u.begin(), u.end());
        // Two folders from the same store mod (a copy made by hand): the newer version counts.
        auto [pos, fresh] = out.emplace(m.store_id, m);
        if (!fresh && compare_versions(m.version, pos->second.version) > 0) pos->second = m;
    }
    return out;
}

}  // namespace launcher::store
