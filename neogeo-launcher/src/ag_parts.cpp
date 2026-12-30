// SPDX-License-Identifier: GPL-3.0-only
// See ag_parts.h. The numbers in these files have their smallest byte first.
//
// engines/<id>.part: "AGPART1\n", the mark (8 letters), how many files (4 bytes), how many blocks (4), how many bytes come out
// (8). Then for each block: how many bytes it has packed (8) and unpacked (8), whether it is of programs and went through the
// filter below (1), LZMA's properties (5), the CRC-32 of what comes out (4). Then the blocks. Each can be unpacked by itself,
// so several are at the same time. What comes out of all of them, in order: for each file the length of its name (2), the
// name with "/" between folders, its size (8); then the files' contents.
//
// runtime/capcom.whole and runtime/ag-<game>-v1.part: "AGDIFF1\n", the mark, the mark of the whole one (8 and 8 letters), how
// many bytes come out (8), one zstd frame with a checksum. The whole one is the "prefix" of each other's frame.
#include "ag_parts.h"
#include "ag_paths.h"
#include "platform.h"
#include "../third_party/libchdr/deps/lzma-26.02/include/LzmaDec.h"
#include "../third_party/libchdr/deps/zstd-1.5.7/zstd.h"
#include "miniz.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <new>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
namespace {
fs::path at(const std::string &p) { return fs::u8path(p); }
bool there(const std::string &p) { std::error_code x; return fs::exists(at(p), x); }
std::string place() { return ag::paths::cache() + "/parts"; }
std::string packed(const std::string &id) { return ag::paths::package() + "/engines/" + id + ".part"; }
std::string whole_file() { return ag::paths::runtime() + "/capcom.whole"; }

struct Close { void operator()(FILE *f) const { fclose(f); } };
using File = std::unique_ptr<FILE, Close>;
File file(const std::string &p, const char *how) { return File(plat_fopen(p.c_str(), how)); }
bool jump(FILE *f, uint64_t to)
{
#ifdef _WIN32
    return !_fseeki64(f, (long long)to, SEEK_SET);
#else
    return !fseeko(f, (off_t)to, SEEK_SET);
#endif
}
uint64_t number(const unsigned char *p, int bytes) { uint64_t v = 0; while (bytes-- > 0) v = v << 8 | p[bytes]; return v; }
std::string letters(const unsigned char *p)          /* a mark: 8 of 0-9 a-f, else "" */
{
    const std::string s((const char *)p, 8);
    return s.find_first_not_of("0123456789abcdef") == std::string::npos ? s : "";
}

/* the packed engines and their marks: looked at once, for as long as the program runs */
const std::map<std::string, std::string> &known()
{
    static const std::map<std::string, std::string> all = [] {
        std::map<std::string, std::string> v;
        std::error_code x;
        for (fs::directory_iterator i(at(ag::paths::package() + "/engines"), x), end; !x && i != end; i.increment(x)) {
            if (i->path().extension() != ".part") continue;
            const std::string id = i->path().stem().u8string();
            unsigned char head[16];
            const File f = file(packed(id), "rb");
            if (!f || fread(head, 1, sizeof head, f.get()) != sizeof head || memcmp(head, "AGPART1\n", 8)) continue;
            if (const std::string m = letters(head + 8); !m.empty()) v[id] = m;
        }
        return v;
    }();
    return all;
}

/* Only one program at a time opens a part: the library and a game, or two of the same game, can want it at once */
class Alone {
#ifdef _WIN32
    HANDLE h = INVALID_HANDLE_VALUE;
public:
    explicit Alone(const std::string &p)
    {
        for (int i = 0; i < 1800 && h == INVALID_HANDLE_VALUE; i++) {   /* (three minutes: a slow disk, a big part) */
            h = CreateFileW(at(p).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            if (h == INVALID_HANDLE_VALUE) Sleep(100);
        }
    }
    ~Alone() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
#else
    int h = -1;
public:
    explicit Alone(const std::string &p) { h = ::open(p.c_str(), O_CREAT | O_RDWR, 0644); if (h >= 0) flock(h, LOCK_EX); }
    ~Alone() { if (h >= 0) ::close(h); }
#endif
    Alone(const Alone &) = delete;
    Alone &operator=(const Alone &) = delete;
};

const char *const DAMAGED = "A part of the launcher is damaged. Unpack the whole Arcade Launcher ZIP again: your games, saves and settings stay.";
const char *const NOT_WRITTEN = "The launcher cannot write into its own folder. Move that folder to a place of yours, for example Documents, and try again.";
bool room(uint64_t bytes, std::string &why)
{
    std::error_code x;
    const auto s = fs::space(at(place()), x);
    const uint64_t want = bytes + (200ull << 20);
    if (x || s.available >= want) return true;
    why = "There is not enough room on the drive where the launcher is. It needs " + std::to_string((want - s.available + (1u << 20) - 1) >> 20) + " MB more there.";
    return false;
}
/* what was made under another name gets its own, when it is complete. (A virus scanner may still be looking at it) */
bool finished(const std::string &from, const std::string &to)
{
    std::error_code x;
    for (int i = 0; i < 50; i++) {
        fs::rename(at(from), at(to), x);
        if (!x) return true;
        plat_sleep_us(100000);
    }
    return false;
}
/* what lies there of the same part from an older package goes. What a program is just using cannot be renamed and stays */
void tidy(const std::string &name, const std::string &keep)
{
    std::error_code x;
    std::vector<fs::path> old;
    for (fs::directory_iterator i(at(place()), x), end; !x && i != end; i.increment(x)) {
        const std::string n = i->path().filename().u8string();
        if (n.size() == keep.size() && n != keep && !n.compare(0, name.size() + 1, name + "-")) old.push_back(i->path());
    }
    for (const auto &p : old) {
        fs::path gone = p;
        gone += ".gone";
        fs::rename(p, gone, x);
        if (!x) fs::remove_all(gone, x);
    }
}

/* ---- a separate engine ---- */
struct Block { uint64_t from = 0, packed = 0, size = 0; bool programs = false; unsigned char props[5] = {}; uint32_t crc = 0; };
using Bytes = std::unique_ptr<unsigned char[]>;
Bytes bytes(uint64_t n) { return Bytes(new (std::nothrow) unsigned char[(size_t)std::max<uint64_t>(n, 1)]); }

/* The filter for programs of the .xz format ("x86"): in front of the packing the distance of a call (E8) or a jump (E9) became
   the place it goes to, which is the same bytes each time the same function is called. Here it becomes a distance again.
   seen: which of the last bytes were such a code too. Their distances would lie over this one's */
void distances_again(unsigned char *p, size_t n)
{
    auto end = [](unsigned v) { return v == 0 || v == 0xff; };
    static const unsigned part[5] = { 0, 1, 2, 2, 3 };
    unsigned seen = 0;
    size_t last = (size_t)0 - 5;
    for (size_t i = 0; i + 5 <= n; ) {
        if ((p[i] & 0xfe) != 0xe8) { i++; continue; }
        const size_t away = i - last;
        last = i;
        if (away > 5) seen = 0;
        else for (size_t k = 0; k < away; k++) seen = (seen & 0x77) << 1;
        const unsigned top = p[i + 4];
        if (!end(top) || (seen >> 1) > 4 || (seen >> 1) == 3) {
            seen |= end(top) ? 0x11 : 1;
            i++;
            continue;
        }
        uint32_t v = (uint32_t)number(p + i + 1, 4), to;
        const uint32_t here = (uint32_t)(i + 5);
        for (;;) {
            to = v - here;
            if (!seen) break;
            const unsigned shift = 24 - part[seen >> 1] * 8;
            if (!end(to >> shift & 0xff)) break;
            v = to ^ (uint32_t)((1ull << (shift + 8)) - 1);
        }
        p[i + 1] = (unsigned char)to;
        p[i + 2] = (unsigned char)(to >> 8);
        p[i + 3] = (unsigned char)(to >> 16);
        p[i + 4] = to >> 24 & 1 ? 0xff : 0;
        i += 5;
        seen = 0;
    }
}
Bytes unpack(const std::string &part, const Block &b)      /* nullptr: damaged, or no memory for it */
{
    const File f = file(part, "rb");
    Bytes in = bytes(b.packed), out = bytes(b.size);
    if (!f || !in || !out || !jump(f.get(), b.from) || fread(in.get(), 1, (size_t)b.packed, f.get()) != b.packed) return nullptr;
    static const ISzAlloc memory = { [](ISzAllocPtr, size_t n) -> void * { return malloc(n); }, [](ISzAllocPtr, void *p) { free(p); } };
    SizeT made = (SizeT)b.size, used = (SizeT)b.packed;
    ELzmaStatus status;
    if (LzmaDecode(out.get(), &made, in.get(), &used, b.props, sizeof b.props, LZMA_FINISH_ANY, &status, &memory) != SZ_OK || made != b.size) return nullptr;
    if (b.programs) distances_again(out.get(), (size_t)b.size);
    return (uint32_t)mz_crc32(MZ_CRC32_INIT, out.get(), (size_t)b.size) == b.crc ? std::move(out) : nullptr;
}

bool good_name(const std::string &n)
{
    if (n.empty() || n.front() == '/' || n.back() == '/' || n.find_first_of(":\\") != std::string::npos || n.find('\0') != std::string::npos) return false;
    return n.find("//") == std::string::npos && ("/" + n + "/").find("/../") == std::string::npos;
}
/* takes what comes out of the blocks and makes the files of it */
class Files {
    std::string to, list, folder, name;
    uint64_t left;                                   /* files still to be named */
    std::vector<std::pair<std::string, uint64_t>> all;
    size_t now = 0;
    uint64_t rest = 0;                               /* of the file that is open */
    File out;
    bool done() { const bool ok = !fflush(out.get()); out.reset(); now++; return ok; }
    bool next()                                      /* the next file with something in it; the empty ones before it are made too */
    {
        while (!out && now < all.size()) {
            name = to + "/" + all[now].first;
            rest = all[now].second;
            const std::string dir = name.substr(0, name.rfind('/'));
            if (dir != folder) { std::error_code x; fs::create_directories(at(dir), x); folder = dir; }
            out = file(name, "wb");
            if (!out || (!rest && !done())) return false;
        }
        return true;
    }
public:
    bool broken = false;                             /* the list makes no sense (else what failed is the writing) */
    Files(std::string folder_, uint64_t files) : to(std::move(folder_)), left(files) {}
    bool take(const unsigned char *p, uint64_t n)
    {
        while (left && n) {                          /* (the list may go on in the next block) */
            size_t want = 2;
            if (list.size() >= 2) want = 2 + (size_t)number((const unsigned char *)list.data(), 2) + 8;
            const size_t k = (size_t)std::min<uint64_t>(n, want - list.size());
            list.append((const char *)p, k); p += k; n -= k;
            if (list.size() < want || want == 2) continue;
            std::string one = list.substr(2, want - 10);
            if (!good_name(one)) { broken = true; return false; }
            all.push_back({ std::move(one), number((const unsigned char *)list.data() + want - 8, 8) });
            list.clear();
            left--;
        }
        while (n) {
            if (!next()) return false;
            if (!out) { broken = true; return false; }   /* (more came out than the files have) */
            const size_t k = (size_t)std::min(n, rest);
            if (fwrite(p, 1, k, out.get()) != k) return false;
            p += k; n -= k; rest -= k;
            if (!rest && !done()) return false;
        }
        return true;
    }
    bool complete() { return !left && next() && !out; }
};

bool open_engine(const std::string &id, const std::string &mark, std::string &why)
{
    const std::string name = id + "-" + mark, to = place() + "/" + name, part = to + ".new", from = packed(id);
    std::error_code x;
    if (there(to)) return true;
    fs::create_directories(at(place()), x);
    const Alone alone(place() + "/" + id + ".lock");
    if (there(to)) return true;                      /* (another program has done it meanwhile) */
    fs::remove_all(at(part), x);

    why = DAMAGED;
    unsigned char head[32], one[26];
    std::vector<Block> blocks;
    uint64_t files = 0, all = 0;
    {
        const File f = file(from, "rb");
        if (!f || fread(head, 1, sizeof head, f.get()) != sizeof head) return false;
        files = number(head + 16, 4);
        all = number(head + 24, 8);
        const uint64_t count = number(head + 20, 4);
        if (count > 4096) return false;
        uint64_t begins = sizeof head + count * sizeof one, sum = 0;
        for (uint64_t i = 0; i < count; i++) {
            if (fread(one, 1, sizeof one, f.get()) != sizeof one) return false;
            Block b;
            b.from = begins;
            b.packed = number(one, 8);
            b.size = number(one + 8, 8);
            b.programs = one[16] != 0;
            memcpy(b.props, one + 17, 5);
            b.crc = (uint32_t)number(one + 22, 4);
            if (b.size > (1ull << 30) || b.packed > (1ull << 30)) return false;
            begins += b.packed;
            sum += b.size;
            blocks.push_back(b);
        }
        if (sum != all || !count) return false;
    }
    if (!room(all, why)) return false;
    fs::create_directories(at(part), x);
    bool ok = !x;
    why = ok ? DAMAGED : NOT_WRITTEN;
    {
        Files writer(part, files);
        std::deque<std::future<Bytes>> work;         /* a few blocks are unpacked while the ones before them are written */
        const size_t many = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u);
        for (size_t i = 0, begun = 0; ok && i < blocks.size(); i++) {
            for (; begun < blocks.size() && begun < i + many; begun++) work.push_back(std::async(std::launch::async, [&from, b = blocks[begun]] { return unpack(from, b); }));
            const Bytes got = work.front().get();
            work.pop_front();
            ok = got != nullptr;
            if (ok && !writer.take(got.get(), blocks[i].size)) { ok = false; if (!writer.broken) why = NOT_WRITTEN; }
        }
        for (auto &w : work) w.wait();
        if (ok && !writer.complete()) ok = false;
    }
    if (ok && !finished(part, to)) { ok = false; why = NOT_WRITTEN; }
    if (!ok) { fs::remove_all(at(part), x); return false; }
    tidy(id, name);
    why.clear();
    return true;
}

/* ---- a Capcom part ---- */
struct Difference { std::string mark, whole; uint64_t size = 0; std::vector<char> frame; };
bool read(const std::string &p, Difference &d, bool all)
{
    const File f = file(p, "rb");
    unsigned char head[32];
    if (!f || fread(head, 1, sizeof head, f.get()) != sizeof head || memcmp(head, "AGDIFF1\n", 8)) return false;
    d.mark = letters(head + 8);
    d.whole = letters(head + 16);
    d.size = number(head + 24, 8);
    if (d.mark.empty() || d.whole.empty() || !d.size || d.size > (256ull << 20)) return false;
    std::vector<char> b(all ? 1 << 20 : 0);
    if (all) for (size_t n; (n = fread(b.data(), 1, b.size(), f.get())) > 0;) d.frame.insert(d.frame.end(), b.data(), b.data() + n);
    return true;
}
bool unpack(const Difference &d, const std::vector<char> &like, std::vector<char> &out)
{
    out.resize((size_t)d.size);
    const std::unique_ptr<ZSTD_DCtx, size_t (*)(ZSTD_DCtx *)> z(ZSTD_createDCtx(), ZSTD_freeDCtx);
    if (!z || (!like.empty() && ZSTD_isError(ZSTD_DCtx_refPrefix(z.get(), like.data(), like.size())))) return false;
    const size_t n = ZSTD_decompressDCtx(z.get(), out.data(), out.size(), d.frame.data(), d.frame.size());
    return !ZSTD_isError(n) && n == out.size();       /* (zstd has compared its checksum) */
}
bool rebuilt(const std::string &path, std::vector<char> &out)
{
    Difference own, first;
    std::vector<char> like;
    return read(path, own, true) && read(whole_file(), first, true) && own.whole == first.mark && unpack(first, {}, like) && unpack(own, like, out);
}
bool difference(const std::string &path) { return path.size() > 5 && !path.compare(path.size() - 5, 5, ".part"); }
/* "<package>/runtime/ag-sfa-v1.part" -> "<cache>/parts/ag-sfa-v1-1a2b3c4d.dll"; "": it is damaged */
std::string opened(const std::string &path, std::string &stem)
{
    Difference d;
    if (!read(path, d, false)) return "";
    stem = at(path).stem().u8string();
    return place() + "/" + stem + "-" + d.mark + ".dll";
}
bool open_capcom(std::string &path, std::string &why)
{
    std::string stem;
    const std::string to = opened(path, stem), part = to + ".new";
    why = DAMAGED;
    if (to.empty()) return false;
    std::error_code x;
    fs::create_directories(at(place()), x);
    if (!there(to)) {
        const Alone alone(place() + "/" + stem + ".lock");
        if (!there(to)) {
            std::vector<char> own;
            if (!rebuilt(path, own) || !room(own.size(), why)) return false;
            why = NOT_WRITTEN;
            File f = file(part, "wb");
            const bool ok = f && fwrite(own.data(), 1, own.size(), f.get()) == own.size() && !fflush(f.get());
            f.reset();
            if (!ok || !finished(part, to)) { fs::remove(at(part), x); return false; }
            tidy(stem, to.substr(to.rfind('/') + 1));
        }
    }
    path = to;
    why.clear();
    return true;
}

/* "<cache>/parts/n64-1a2b3c4d/Core/mupen64plus.dll" -> "n64"; "": it belongs to no packed engine */
std::string engine_of(const std::string &path)
{
    for (const auto &[id, mark] : known())
        if (const std::string own = place() + "/" + id + "-" + mark; !path.compare(0, own.size(), own) && (path.size() == own.size() || path[own.size()] == '/')) return id;
    return "";
}
}

namespace ag::parts {
std::string mark(const std::string &id) { const auto i = known().find(id); return i == known().end() ? "" : i->second; }
std::string engine(const std::string &id) { const std::string m = mark(id); return m.empty() ? "" : place() + "/" + id + "-" + m; }
std::vector<std::string> engines() { std::vector<std::string> v; for (const auto &e : known()) v.push_back(e.first); return v; }
std::string core(const std::string &file)
{
    static const std::string away = "../engines/";
    if (!file.compare(0, away.size(), away))
        if (const size_t slash = file.find('/', away.size()); slash != std::string::npos)
            if (const std::string own = engine(file.substr(away.size(), slash - away.size())); !own.empty()) return own + file.substr(slash);
    return paths::package() + "/cores/" + file;
}
std::string capcom(const std::string &name)
{
    for (const char *ending : { ".part", ".dll" }) {   // (a package that was unpacked over an older one can have both: the packed one is of this launcher)
        const std::string p = paths::runtime() + "/" + name + ending;
        std::error_code x;
        if (fs::is_regular_file(at(p), x)) return p;
    }
    return "";
}
bool waits(const std::string &path)
{
    if (const std::string id = engine_of(path); !id.empty()) return !there(engine(id));
    std::string stem;
    const std::string to = difference(path) ? opened(path, stem) : "";
    return !to.empty() && !there(to);
}
bool open(std::string &path, std::string &why)
{
    if (const std::string id = engine_of(path); !id.empty()) return open_engine(id, mark(id), why);
    return !difference(path) || open_capcom(path, why);
}
bool whole(const std::string &path) { std::vector<char> own; return !difference(path) || rebuilt(path, own); }
}

/* --ag-parts [engine or Capcom part…]: opens the packed engines of this package, all of them or those named: for the checks of
   a package (scripts/stage_pilot.sh, scripts/test_parts.sh) */
int ag_parts_main(int argc, char **argv)
{
    std::vector<std::string> names(argv + 2, argv + argc);
    if (names.empty()) names = ag::parts::engines();
    int wrong = 0;
    for (const auto &n : names) {
        std::string path = n.compare(0, 3, "ag-") ? ag::parts::engine(n) : ag::parts::capcom(n), why = "it is not packed here";
        const bool ok = !path.empty() && ag::parts::open(path, why);
        printf("%s %s %s\n", ok ? "OK" : "NO", n.c_str(), ok ? path.c_str() : why.c_str());
        wrong += !ok;
    }
    return wrong ? 1 : 0;
}
