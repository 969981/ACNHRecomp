// The shader cache builder: the player started by the launcher with NX_BUILD_PIPELINES=1 (launcher/pipeline.cpp)
// compiles every pipeline it can know of into the pipeline cache before the game runs, on every core, and ends.
//
// What it builds, and from what:
//   - every program of the game's shader containers (<data root>/spirv/programs.tsv, written by the shader tool when
//     the game folder is prepared): its stage libraries, as the game queues them when it binds the program
//     (queue_stages). A draw then only links them. Render state is not needed: the libraries depend on module,
//     specialization and layout alone (stage_task).
//   - the programs that pair blocks embedded in main, which no container lists: the game pairs them in its code. Every
//     vertex block of main or of a layout archive with every fragment block of main (results.tsv's group column); of
//     159 programs a session drew, the 5 no container lists were all of this kind.
//   - every compute shader (<data root>/spirv/compute.tsv: its control section's values), as the game queues it when
//     it loads the shader.
//   - every pipeline an earlier session built (<cache>.keys): whole, and its stages as a draw links them.
//
// <cache>.built holds what the last complete build was made for (Stamp): the same driver, shader lists and module
// settings, and only the .keys records added since are built; nothing added, and the builder ends before the device
// and the cache are made. <data root>/pipelines_build.txt is the progress the launcher shows: "<phase> <done> <total>",
// phase 0 preparing, 1 compiling, 2 finished.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "config.h"
#include "nvn_pipeline.h"
#include "nvn_vk.h"
#include "platform.h"
#include "save_storage.h"

namespace nx {

namespace {

using namespace nx::nvn;
using namespace nx::vk;

std::string read_text(const std::string& path) {
    std::string out;
    if (FILE* f = plat::fopen_utf8(path, "rb")) {
        char buf[1 << 16];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) out.append(buf, n);
        std::fclose(f);
    }
    return out;
}

std::vector<std::vector<std::string>> read_tsv(const std::string& path) {  // rows after the header
    std::vector<std::vector<std::string>> rows;
    std::istringstream in(read_text(path));
    std::string line;
    for (bool header = true; std::getline(in, line); header = false) {
        if (header || line.empty()) continue;
        if (line.back() == '\r') line.pop_back();
        std::vector<std::string>& r = rows.emplace_back();
        for (size_t at = 0;;) {
            size_t tab = line.find('\t', at);
            r.push_back(line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
            if (tab == std::string::npos) break;
            at = tab + 1;
        }
    }
    return rows;
}

// What the modules are made from besides the shaders: the settings that change them (video.hdr: the HDR replacements;
// video.temporal: object motion) and the switches the module code reads (nvn_spirv*.cpp, nvn_shaders.cpp). The rest
// of config.ini (volume, language, mods, the window) builds nothing.
std::string module_settings() {
    std::string out = "hdr=" + config_get("video.hdr") + " temporal=" + config_get("video.temporal");
    for (const char* e : {"NX_HDR", "NX_TEMPORAL", "NX_CLIP_Z_PATCH", "NX_ZERO_VS_OUTPUTS", "NX_DEPTH_PASS_COLOUR",
                          "NX_INT_ATTRIBS", "NX_INVARIANT", "NX_NO_CONTRACTION", "NX_FLOAT_CONTROLS", "NX_DYNAMIC_UBO",
                          "NX_NAN_COORDS", "NX_R11G11B10_RAW", "NX_TAA_MIP_BIAS", "NX_SPIRV_OPT"})
        if (const char* v = std::getenv(e)) out += std::string(" ") + e + "=" + v;
    return out;
}

// The driver's cache identity, the shader lists and module_settings: what everything built depends on.
template <class Digest>
std::string base_stamp(const std::string& programs, const std::string& compute, Digest digest) {
    VkPhysicalDeviceProperties p{};
    p_vkGetPhysicalDeviceProperties(vk_physical(), &p);
    std::string s =
        std::to_string(p.vendorID) + " " + std::to_string(p.deviceID) + " " + std::to_string(p.driverVersion) + " ";
    for (uint8_t b : p.pipelineCacheUUID) s += "0123456789abcdef"[b >> 4], s += "0123456789abcdef"[b & 15];
    return digest(s + "\n" + digest(programs) + "\n" + digest(compute) + "\n" + module_settings());
}

// <cache>.built: "base <base_stamp>\nkeys <records built> <digest of .keys up to them>\n".
struct Stamp {
    std::string base, keys_file;  // keys_file: <cache>.keys as it is now
    struct Built {
        std::string base, keys;
        size_t records = 0;
    };
    static Built parse(const std::string& text) {
        Built b;
        std::istringstream in(text);
        std::string word;
        while (in >> word)
            if (word == "base") in >> b.base;
            else if (word == "keys") in >> b.records >> b.keys;
        return b;
    }
    static constexpr size_t kHeader = 8;  // .keys: magic, record size (warm_save)
    size_t records() const { return keys_file.size() > kHeader ? (keys_file.size() - kHeader) / sizeof(WarmRec) : 0; }
    std::string_view prefix(size_t n) const {
        return std::string_view(keys_file).substr(0, std::min(keys_file.size(), kHeader + n * sizeof(WarmRec)));
    }
    std::string text(const std::string& keys_digest, size_t n) const {
        return "base " + base + "\nkeys " + std::to_string(n) + " " + keys_digest + "\n";
    }
};

void write_progress(const std::string& path, int phase, size_t done, size_t total) {
    if (FILE* f = plat::fopen_utf8(path, "wb")) {
        std::fprintf(f, "%d %zu %zu\n", phase, done, total);
        std::fclose(f);
    }
}

}  // namespace

int pipeline_builder_main() {
    const std::string root = plat::data_root(), progress_path = root + "/pipelines_build.txt";
    write_progress(progress_path, 0, 0, 0);
    // The stamp first, from the GPU alone: an up-to-date cache costs no device, no cache load, no DLSS.
    if (!vk_pick_gpu()) {
        log("pipeline builder: no Vulkan GPU");
        return 1;
    }
    const std::string programs_path = root + "/spirv/programs.tsv", compute_path = root + "/spirv/compute.tsv";
    const std::string programs_text = read_text(programs_path);
    if (programs_text.empty()) {
        // A game folder prepared before the shader tool wrote it: the next preparation does.
        log("pipeline builder: no %s: prepare the game folder again to build every program", programs_path.c_str());
    }
    auto digest = [](std::string_view s) {
        return std::to_string(hash_bytes(reinterpret_cast<const unsigned char*>(s.data()), s.size()));
    };
    const Stamp now = {base_stamp(programs_text, read_text(compute_path), digest),
                       read_text(pipeline_cache_sibling(".keys"))};
    const std::string stamp_path = pipeline_cache_sibling(".built");
    const Stamp::Built last = Stamp::parse(read_text(stamp_path));
    const size_t nrecs = now.records();
    const bool everything = last.base != now.base;
    // .keys is only appended to (warm_save): the records the last build had, unchanged, are in the cache already.
    const size_t from =
        !everything && last.records <= nrecs && last.keys == digest(now.prefix(last.records)) ? last.records : 0;
    if (!everything && from == nrecs) {
        log("pipeline builder: the pipeline cache is complete for this driver and these settings");
        write_progress(progress_path, 2, 1, 1);
        return 0;
    }
    if (!vk_open() || !pipeline_cache()) {
        log("pipeline builder: no Vulkan device or no pipeline cache");
        return 1;
    }

    size_t missing = 0;
    auto stage = [&](const std::string& hash) {
        const ShaderInfo* s = hash.empty() ? nullptr : shader_from_spirv(hash);
        missing += !hash.empty() && !s;
        return s;
    };
    // The programs and compute shaders depend on nothing .keys holds: built again only when the base changed.
    std::vector<std::vector<const ShaderInfo*>> programs;
    std::vector<const ShaderInfo*> computes;
    size_t listed = 0;
    if (everything) {
        std::set<std::pair<const ShaderInfo*, const ShaderInfo*>> pairs;
        for (const auto& r : read_tsv(programs_path))
            if (const ShaderInfo* vs = stage(r[0]); vs && vs->stage == ShaderStage::Vertex) {
                const ShaderInfo* fs = r.size() > 1 ? stage(r[1]) : nullptr;
                if (!fs || fs->stage == ShaderStage::Fragment) pairs.insert({vs, fs});
            }
        listed = pairs.size();
        std::vector<const ShaderInfo*> main_vs, main_fs;
        for (const auto& r : read_tsv(root + "/spirv/results.tsv")) {
            if (r.size() < 3 || (r[1] != "exefs" && r[1].rfind("layout_", 0) != 0)) continue;
            const ShaderInfo* s = r[2] == "vertex" || (r[2] == "fragment" && r[1] == "exefs") ? stage(r[0]) : nullptr;
            if (s) (s->stage == ShaderStage::Vertex ? main_vs : main_fs).push_back(s);
        }
        for (const ShaderInfo* vs : main_vs)
            for (const ShaderInfo* fs : main_fs) pairs.insert({vs, fs});
        for (const auto& [vs, fs] : pairs) programs.push_back(fs ? std::vector{vs, fs} : std::vector{vs});

        // compute.tsv (the shader tool, from the control sections): hash, work-group size, shared memory bytes.
        for (const auto& r : read_tsv(compute_path)) {
            if (r.size() < 5) continue;
            ShaderControl c;
            c.valid = true;
            for (int i = 0; i < 3; i++) c.local_size[i] = uint32_t(std::strtoul(r[1 + i].c_str(), nullptr, 10));
            c.shared_size = uint32_t(std::strtoul(r[4].c_str(), nullptr, 10));
            const ShaderInfo* s = shader_from_spirv(r[0], &c);
            missing += !s;
            if (s && s->stage == ShaderStage::Compute) computes.push_back(s);
        }
    }

    std::vector<WarmRec> recs;
    warm_load(recs);
    std::vector<PipelineKey> keys;
    for (size_t i = from; i < recs.size(); i++) {
        PipelineKey k = recs[i].key;
        k.vs = stage(recs[i].vs), k.fs = recs[i].fs[0] ? stage(recs[i].fs) : nullptr;
        if (k.vs && (k.fs || !recs[i].fs[0])) keys.push_back(k);
    }
    const bool motion = temporal_object_motion_on() && temporal_on();  // as temporal_allow sets it for each submit
    log("pipeline builder: %zu programs listed, %zu pairing main's blocks, %zu compute shaders, %zu recorded pipelines "
        "(%zu built before); %zu stages without SPIR-V; %u threads, %s, object motion %s",
        listed, programs.size() - listed, computes.size(), keys.size(), from, missing,
        std::max(1u, std::thread::hardware_concurrency()),
        vk_pipeline_libraries() ? "stage libraries" : "no stage libraries (whole pipelines only)",
        motion ? "on" : "off");

    const uint64_t t0 = plat::monotonic_ns();
    uint64_t shown = 0, saved = t0;
    build_offline(programs, computes, keys, motion, [&](int phase, size_t done, size_t total) {
        const uint64_t at = plat::monotonic_ns();
        if (done != total && at - shown < 100'000'000ull) return;
        shown = at;
        write_progress(progress_path, phase, done, total);
        // A builder stopped part way keeps what it compiled: the cache is written every minute.
        if (at - saved > 60'000'000'000ull) saved = at, pipeline_cache_save_now();
    });
    pipeline_cache_save_now();
    save_storage::write_whole(std::filesystem::u8path(stamp_path), now.text(digest(now.prefix(nrecs)), nrecs));
    write_progress(progress_path, 2, 1, 1);
    log("pipeline builder: done in %.1f s", double(plat::monotonic_ns() - t0) / 1e9);
    return 0;
}

}  // namespace nx
