// DVD replacement over an extracted disc (files/ plus sys/fst.bin, sys/boot.bin).
#include "host.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>

using namespace xdh;

namespace {

struct Entry {
    bool dir = false;
    std::string name;
    u32 offset = 0, length = 0;  // file: disc offset and size; dir: parent and next
    std::string host_path;
};

std::vector<Entry> g_fst;
std::map<u32, u32> g_by_offset;  // disc offset -> entry
// Open disc files, most recently used last. The disc has about 2,500 and a session keeps
// opening more; the C runtime on Windows allows 512 at a time.
std::vector<std::pair<u32, std::FILE*>> g_files;
constexpr size_t kMaxOpenFiles = 64;

std::vector<u8> read_file(const std::string& path)
{
    std::vector<u8> data;
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return data;
    std::fseek(f, 0, SEEK_END);
    long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    data.resize(size_t(n));
    if (n > 0 && std::fread(data.data(), 1, size_t(n), f) != size_t(n)) data.clear();
    std::fclose(f);
    return data;
}

u32 be32(const u8* p) { return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3]; }

bool same(const std::string& a, const std::string& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}

s32 lookup(const std::string& path)
{
    if (g_fst.empty()) return -1;
    u32 dir = 0;
    size_t pos = 0;
    while (pos <= path.size()) {
        size_t slash = path.find('/', pos);
        std::string part = path.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        pos = slash == std::string::npos ? path.size() + 1 : slash + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            dir = g_fst[dir].offset;
            continue;
        }
        u32 end = dir == 0 ? g_fst[0].length : g_fst[dir].length;
        u32 found = 0;
        for (u32 i = dir + 1; i < end;) {
            if (same(g_fst[i].name, part)) {
                found = i;
                break;
            }
            i = g_fst[i].dir ? g_fst[i].length : i + 1;
        }
        if (!found) return -1;
        dir = found;
        if (!g_fst[found].dir && pos <= path.size()) return -1;
    }
    return s32(dir);
}

std::FILE* open_entry(u32 entry)
{
    auto it = std::find_if(g_files.begin(), g_files.end(), [&](const auto& open) { return open.first == entry; });
    if (it != g_files.end()) {
        std::rotate(it, it + 1, g_files.end());
        return g_files.back().second;
    }
    if (g_files.size() >= kMaxOpenFiles) {
        std::fclose(g_files.front().second);
        g_files.erase(g_files.begin());
    }
    std::FILE* f = std::fopen(g_fst[entry].host_path.c_str(), "rb");
    if (!f) fatal("cannot open disc file %s (%s)", g_fst[entry].host_path.c_str(), std::strerror(errno));
    g_files.emplace_back(entry, f);
    return f;
}

s32 read_at(u32 file_info, u32 addr, u32 length, u32 offset)
{
    u32 start = rd32(file_info + 0x30);
    auto it = g_by_offset.find(start);
    if (it == g_by_offset.end()) fatal("DVD read from unknown file (disc offset 0x%08x)", start);
    const Entry& e = g_fst[it->second];
    if (u64(addr) - XD_MEM1_BASE + length > XD_MEM1_SIZE) fatal("DVD read to 0x%08x+%u outside MEM1", addr, length);
    u32 avail = offset < e.length ? e.length - offset : 0;
    u32 n = length < avail ? length : avail;
    std::FILE* f = open_entry(it->second);
    std::fseek(f, long(offset), SEEK_SET);
    if (n && std::fread(host(addr), 1, n, f) != n) fatal("short read from %s", e.host_path.c_str());
    if (n < length) std::memset(host(addr + n), 0, length - n);
    static const bool trace = std::getenv("XD_DVD_TRACE") != nullptr;  // log every read
    if (trace) log("DVD read %s +0x%x 0x%x -> 0x%08x", e.name.c_str(), offset, length, addr);
    return s32(length);
}

} // namespace

namespace xdh {

void dvd_init_host()
{
    const std::string& root = settings().disc_root;
    std::vector<u8> boot = read_file(root + "/sys/boot.bin");
    if (boot.size() < 0x440) fatal("no extracted game disc at %s (missing sys/boot.bin)", root.c_str());
    if (std::memcmp(boot.data(), "GXXE01", 6) != 0) fatal("unsupported disc: only retail USA GXXE01 is supported");
    std::memcpy(host(0x80000000), boot.data(), 0x20);

    std::vector<u8> fst = read_file(root + "/sys/fst.bin");
    if (fst.size() < 12) fatal("missing %s/sys/fst.bin", root.c_str());
    u32 count = be32(&fst[8]);
    if (u64(count) * 12 > fst.size()) fatal("bad fst.bin");
    // As the apploader leaves it: the FST at the top of MEM1, named in low memory.
    u32 fst_max = be32(&boot[0x42C]);
    u32 fst_at = (0x81800000u - fst_max) & ~31u;
    if (fst.size() > fst_max) fatal("fst.bin is larger than boot.bin allows");
    std::memcpy(host(fst_at), fst.data(), fst.size());
    wr32(0x80000038, fst_at);
    wr32(0x8000003C, fst_max);
    const char* strings = reinterpret_cast<const char*>(&fst[count * 12]);
    g_fst.resize(count);
    for (u32 i = 0; i < count; i++) {
        const u8* p = &fst[i * 12];
        Entry& e = g_fst[i];
        e.dir = p[0] != 0;
        u32 name = be32(p) & 0xffffff;
        e.offset = be32(p + 4);
        e.length = be32(p + 8);
        if (i) e.name = strings + name;
    }
    // Host paths: walk directories (an entry's parent is the directory whose range holds it).
    std::vector<std::string> prefix(count);
    prefix[0] = root + "/files";
    for (u32 i = 1; i < count; i++) {
        // Find the innermost directory containing i.
        u32 parent = 0;
        for (u32 d = i; d-- > 0;)
            if (g_fst[d].dir && (d == 0 ? count : g_fst[d].length) > i) {
                parent = d;
                break;
            }
        g_fst[i].host_path = prefix[parent] + "/" + g_fst[i].name;
        if (g_fst[i].dir)
            prefix[i] = g_fst[i].host_path;
        else
            g_by_offset[g_fst[i].offset] = i;
    }
    log("disc: %u FST entries from %s", count, root.c_str());
}

} // namespace xdh

XDG void xdg_DVDInit() {}
XDG s32 xdg_DVDSetAutoFatalMessaging(u32) { return 0; }
XDG u32 xdg_DVDGetCurrentDiskID() { return 0x80000000; }

XDG s32 xdg_DVDConvertPathToEntrynum(u32 path) { return lookup(guest_string(path)); }

XDG u32 xdg_DVDOpen(u32 path, u32 file_info)
{
    std::string p = guest_string(path);
    s32 entry = lookup(p);
    if (entry <= 0 || g_fst[entry].dir) {
        log("DVDOpen: no file %s", p.c_str());
        return 0;
    }
    std::memset(host(file_info), 0, 0x3c);
    wr32(file_info + 0x30, g_fst[entry].offset);
    wr32(file_info + 0x34, g_fst[entry].length);
    return 1;
}

XDG u32 xdg_DVDClose(u32) { return 1; }

XDG s32 xdg_DVDReadPrio(u32 file_info, u32 addr, u32 length, u32 offset, u32)
{
    return read_at(file_info, addr, length, offset);
}

XDG u32 xdg_DVDReadAsyncPrio(u32 file_info, u32 addr, u32 length, u32 offset, u32 callback, u32)
{
    s32 n = read_at(file_info, addr, length, offset);
    wr32(file_info + 0x0c, 1);  // busy until the callback is delivered
    wr32(file_info + 0x38, callback);
    defer([=] {
        wr32(file_info + 0x0c, 0);
        wr32(file_info + 0x20, u32(n));
        if (callback) call<void>(callback, u32(n), file_info);
    });
    return 1;
}

XDG u32 xdg_DVDSeekAsyncPrio(u32 file_info, u32, u32 callback, u32)
{
    wr32(file_info + 0x0c, 1);
    defer([=] {
        wr32(file_info + 0x0c, 0);
        if (callback) call<void>(callback, u32(0), file_info);
    });
    return 1;
}

XDG s32 xdg_DVDGetCommandBlockStatus(u32 block)
{
    pump();
    return s32(rd32(block + 0x0c));
}

XDG s32 xdg_DVDGetDriveStatus()
{
    pump();
    return 0;
}
