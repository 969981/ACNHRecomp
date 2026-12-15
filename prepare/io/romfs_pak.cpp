// romfs.pak writer (romfs_pak.h), tools/pack_romfs.py in C++.
#include "romfs_pak.h"

#include <algorithm>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <filesystem>
#include <system_error>

#include "inputs.h"
#include "io_util.h"

namespace nx::prepare {

namespace fs = std::filesystem;
using detail::str;
using detail::u8;

namespace {

void put16(std::string& s, uint16_t v) { s += char(v & 0xFF), s += char(v >> 8); }
void put32(std::string& s, uint32_t v) {
    for (int i = 0; i < 4; i++) s += char((v >> (8 * i)) & 0xFF);
}
void put64(std::string& s, uint64_t v) {
    for (int i = 0; i < 8; i++) s += char((v >> (8 * i)) & 0xFF);
}

// The index as it goes into the file.
std::string index_bytes(const RomfsPakLayout& l) {
    std::string h = "NXRP";
    put32(h, 1);
    put32(h, uint32_t(l.files.size()));
    for (const RomfsPakEntry& e : l.files) {
        put16(h, uint16_t(e.path.size()));
        h += e.path;
        put64(h, e.offset);
        put64(h, e.size);
    }
    return h;
}

}  // namespace

bool romfs_pak_layout(const std::string& romfs_dir, RomfsPakLayout& out, std::string& error,
                      const std::vector<std::string>& exclude_root, bool skip_packages) {
    out = {};
    std::error_code ec;
    const fs::path root = u8(romfs_dir);
    if (!fs::is_directory(root, ec)) return error = romfs_dir + ": not a folder", false;
    // os.walk(root) as pack_romfs.py runs it: every file, links to files included (their target's size), links to
    // folders listed but not entered.
    fs::recursive_directory_iterator it(root, fs::directory_options::none, ec), end;
    if (ec) return error = romfs_dir + ": " + ec.message(), false;
    for (; it != end; it.increment(ec)) {
        if (ec) return error = romfs_dir + ": " + ec.message(), false;
        const fs::directory_entry& e = *it;
        const bool link = e.is_symlink(ec);
        if (skip_packages && is_game_package(str(e.path().filename()))) {
            if (e.is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (e.is_directory(ec)) {
            if (link) it.disable_recursion_pending();
            if (it.depth() == 0 && std::find(exclude_root.begin(), exclude_root.end(), str(e.path().filename())) !=
                                       exclude_root.end())
                it.disable_recursion_pending();
            continue;
        }
        const std::u8string g = e.path().lexically_relative(root).generic_u8string();
        const std::string rel(reinterpret_cast<const char*>(g.data()), g.size());
        if (it.depth() == 0 && std::find(exclude_root.begin(), exclude_root.end(), rel) != exclude_root.end()) continue;
        if (!e.is_regular_file(ec))
            return error = str(e.path()) + ": neither a file nor a folder (a broken link?)", false;
        const uint64_t size = e.file_size(ec);
        if (ec) return error = str(e.path()) + ": " + ec.message(), false;
        if (rel.size() > 0xFFFF) return error = str(e.path()) + ": path too long for the pack", false;
        out.files.push_back({rel, str(e.path()), 0, size});
    }
    if (out.files.size() > 0xFFFFFFFFu) return error = romfs_dir + ": too many files for the pack", false;
    std::sort(out.files.begin(), out.files.end(),
              [](const RomfsPakEntry& a, const RomfsPakEntry& b) { return a.path < b.path; });  // bytes = code points
    romfs_pak_place(out);
    return true;
}

void romfs_pak_place(RomfsPakLayout& l) {
    uint64_t h = 12;
    for (const RomfsPakEntry& e : l.files) h += 2 + e.path.size() + 16;
    l.header_size = h;
    uint64_t at = (h + 15) & ~uint64_t(15);
    for (RomfsPakEntry& e : l.files) {
        e.offset = at;
        at = (at + e.size + 15) & ~uint64_t(15);
    }
    l.size = l.files.empty() ? h : l.files.back().offset + l.files.back().size;  // no padding after the last
}

PakResult write_romfs_pak(const std::string& romfs_dir, const std::string& out_path, const RomfsPakOptions& opt) {
    PakResult r;
    RomfsPakLayout l;
    if (!romfs_pak_layout(romfs_dir, l, r.error, opt.exclude_root, opt.skip_packages)) return r;
    return write_romfs_pak(l, out_path, opt);
}

namespace {

// A file read whole (the transform's input): false when it cannot be, or is not `size` bytes any more.
bool read_whole(const std::string& path, uint64_t size, std::string& out, std::string& error) {
    FILE* f = detail::open_file(u8(path), "rb");
    if (!f) return error = "cannot open " + path, false;
    out.resize(size_t(size));
    const bool ok = std::fread(out.data(), 1, out.size(), f) == out.size() && std::fgetc(f) == EOF;
    std::fclose(f);
    if (!ok) return error = path + ": not the size it had when the folder was listed (it changed while being packed)", false;
    return true;
}

// The transform's workers: entries taken in the pack's order, at most `ahead_bytes` of input ahead of the writer.
class Ahead {
public:
    Ahead(const RomfsPakLayout& l, const RomfsPakTransform& t, const std::atomic<bool>* cancel) : l_(l), t_(t), cancel_(cancel) {
        for (size_t k = 0; k < l.files.size(); k++)
            if (t.want && t.want(l.files[k])) todo_.push_back(k);
        results_.resize(todo_.size());
        const unsigned n = std::max(1u, std::min<unsigned>(t.threads, 16));
        for (unsigned i = 0; i < n && !todo_.empty(); i++) workers_.emplace_back([this] { run(); });
    }
    ~Ahead() {
        {
            std::lock_guard<std::mutex> g(m_);
            stop_ = true;
        }
        cv_.notify_all();
        for (std::thread& w : workers_) w.join();
    }
    bool wanted(size_t entry) const { return std::binary_search(todo_.begin(), todo_.end(), entry); }
    // The entry's bytes to pack, once there (the transform's, or the file's as they were); false on an error.
    bool take(size_t entry, std::string& out, std::string& error) {
        const size_t i = size_t(std::lower_bound(todo_.begin(), todo_.end(), entry) - todo_.begin());
        std::unique_lock<std::mutex> g(m_);
        cv_.wait(g, [&] { return results_[i].done || stop_; });
        if (!results_[i].done) return error = "stopped", false;
        Result r = std::move(results_[i]);
        results_[i] = Result{};
        results_[i].done = true;
        taken_ = i + 1;
        held_ -= l_.files[entry].size;
        g.unlock();
        cv_.notify_all();
        if (!r.error.empty()) return error = r.error, false;
        out = std::move(r.out);
        return true;
    }

private:
    struct Result {
        bool done = false;
        std::string out, error;
    };
    void run() {
        for (;;) {
            size_t i;
            {
                std::unique_lock<std::mutex> g(m_);
                // the next one, when what is read ahead leaves room for it (always the one the writer waits for)
                cv_.wait(g, [&] {
                    return stop_ || next_ >= todo_.size() ||
                           next_ == taken_ || held_ + l_.files[todo_[next_]].size <= t_.ahead_bytes;
                });
                if (stop_ || next_ >= todo_.size()) return;
                i = next_++;
                held_ += l_.files[todo_[i]].size;
            }
            Result r;
            const RomfsPakEntry& e = l_.files[todo_[i]];
            std::string in;
            if (cancel_ && cancel_->load()) r.error = "cancelled";
            else if (read_whole(e.source, e.size, in, r.error) && !t_.apply(e, in, r.out)) r.out = std::move(in);
            r.done = true;
            {
                std::lock_guard<std::mutex> g(m_);
                results_[i] = std::move(r);
            }
            cv_.notify_all();
        }
    }
    const RomfsPakLayout& l_;
    const RomfsPakTransform& t_;
    const std::atomic<bool>* cancel_;
    std::vector<size_t> todo_;
    std::vector<Result> results_;
    std::vector<std::thread> workers_;
    std::mutex m_;
    std::condition_variable cv_;
    size_t next_ = 0, taken_ = 0;
    uint64_t held_ = 0;
    bool stop_ = false;
};

}  // namespace

PakResult write_romfs_pak(RomfsPakLayout& l, const std::string& out_path, const PakOptions& opt,
                          const RomfsPakTransform* transform) {
    PakResult r;
    detail::PakOut out(out_path);
    if (!out.open(r.error)) return r;
    std::string index = index_bytes(l);  // its size is the paths': the same once sizes and offsets change
    if (transform ? !out.zeros(index.size(), r.error) : !out.write(index.data(), index.size(), r.error)) return r;
    std::unique_ptr<Ahead> ahead;
    if (transform) ahead = std::make_unique<Ahead>(l, *transform, opt.cancel);
    detail::ProgressPacer pace(opt, l.files.size(), l.size);
    uint64_t done = 0, read = 0;  // files, and bytes of them, packed
    for (size_t k = 0; k < l.files.size(); k++) {
        RomfsPakEntry& e = l.files[k];
        if (opt.cancel && opt.cancel->load()) return r.cancelled = true, r;
        const uint64_t at = (out.written() + 15) & ~uint64_t(15);
        if (!transform && at != e.offset) return r.error = "internal error: pack offsets", r;
        if (!out.zeros(at - out.written(), r.error)) return r;
        e.offset = at;
        if (ahead && ahead->wanted(k)) {
            std::string bytes;
            if (!ahead->take(k, bytes, r.error)) {
                if (opt.cancel && opt.cancel->load()) r.cancelled = true;
                return r;
            }
            if (!out.write(bytes.data(), bytes.size(), r.error)) return r;
            read += e.size;
            e.size = bytes.size();
        } else if (!detail::copy_file_into(e.source, e.size, out, opt.cancel,
                                           [&](uint64_t n) { pace.update(done, read += n); }, r.cancelled, r.error)) {
            return r;
        }
        pace.update(++done, read);
    }
    l.size = l.files.empty() ? index.size() : l.files.back().offset + l.files.back().size;  // no padding after the last
    l.header_size = index.size();
    if (out.written() != l.size) return r.error = "internal error: pack size", r;
    if (transform) {
        index = index_bytes(l);
        if (!out.write_head(index.data(), index.size(), r.error)) return r;
    }
    if (!out.finish(r.error)) return r;
    pace.update(done, l.size, true);
    r.ok = true;
    r.files = l.files.size();
    r.bytes = l.size;
    return r;
}

}  // namespace nx::prepare
