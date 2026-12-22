// Memory card slot A backed by a raw card image (the byte layout of a real
// GameCube card, as Dolphin's .raw files store it). The CARD API runs here over
// that image with the SDK's file system rules (src/dolphin/card in the decomp):
// the header, two alternating directory and block-map copies with check codes
// and checksums, block chains and permissions. Saves written here are the bytes
// a real card would hold. Requests complete at once; callbacks are delivered
// like the hardware interrupts that would end them.
#include "host.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

using namespace xdh;

XDG s64 xdg_OSGetTime();

namespace {
constexpr s32 kReady = 0, kBusy = -1, kNoCard = -3, kNoFile = -4, kIoError = -5, kBroken = -6, kExist = -7,
              kNoEnt = -8, kInsSpace = -9, kNoPerm = -10, kLimit = -11, kNameTooLong = -12, kEncoding = -13,
              kFatal = -128;
constexpr u32 kSector = 0x2000;   // 8 KiB blocks
constexpr u16 kSizeMbit = 16;     // "Memory Card 251": 256 blocks, 5 for the system
constexpr u16 kSystemBlocks = 5;
constexpr u32 kMaxFile = 127;
constexpr u32 kDirEntry = 0x40;
constexpr u8 kPermMask = 0x1C;

// Directory entry fields.
constexpr u32 kEntGame = 0x00, kEntCompany = 0x04, kEntBanner = 0x07, kEntName = 0x08, kEntTime = 0x28,
              kEntIconAddr = 0x2C, kEntIconFormat = 0x30, kEntIconSpeed = 0x32, kEntPerm = 0x34, kEntCopy = 0x35,
              kEntStart = 0x36, kEntLength = 0x38, kEntComment = 0x3C;
// CARDFileInfo fields.
constexpr u32 kFiChan = 0x00, kFiFileNo = 0x04, kFiOffset = 0x08, kFiLength = 0x0C, kFiBlock = 0x10;

u16 be16(const u8* p) { return u16(p[0] << 8 | p[1]); }
u32 be32(const u8* p) { return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3]; }
void put16(u8* p, u16 v) { p[0] = u8(v >> 8); p[1] = u8(v); }
void put32(u8* p, u32 v) { p[0] = u8(v >> 24); p[1] = u8(v >> 16); p[2] = u8(v >> 8); p[3] = u8(v); }

// __CARDCheckSum over big-endian halfwords.
void checksum(const u8* p, u32 length, u8* sum, u8* inv)
{
    u16 s = 0, i = 0;
    for (u32 n = 0; n < length; n += 2) {
        u16 w = be16(p + n);
        s = u16(s + w);
        i = u16(i + u16(~w));
    }
    put16(sum, s == 0xFFFF ? 0 : s);
    put16(inv, i == 0xFFFF ? 0 : i);
}

struct Card {
    std::string path;
    std::vector<u8> image;  // the whole card
    bool attached = false;
    s32 result = kNoCard;
    u32 work = 0;     // guest work area: header, 2 directories, 2 block maps
    int dir = -1;     // copy that is current (and written next)
    int fat = -1;
    u16 cblock = 0;
    u8 game[4] = {}, company[2] = {};
    u32 detach = 0;

    u8* w(u32 block) { return host(work + block * kSector); }
    u8* cur_dir() { return w(1 + dir); }
    u8* cur_fat() { return w(3 + fat); }
    u8* ent(u32 no) { return cur_dir() + no * kDirEntry; }
    u16 fat_at(u32 i) { return be16(cur_fat() + 2 * i); }
    void set_fat(u32 i, u16 v) { put16(cur_fat() + 2 * i, v); }
    bool valid_block(u32 b) const { return b >= kSystemBlocks && b < cblock; }
};
Card g_card;

u32 seconds_since_2000();

#ifdef _WIN32
HANDLE g_lock = INVALID_HANDLE_VALUE;
#else
int g_lock = -1;
#endif

// Holds the card for this process until it ends, so that two running games cannot
// overwrite each other's saves from their own copies of the card. Only other copies of
// the port see the lock: reading, copying or replacing the file stays possible.
bool lock_card()
{
#ifdef _WIN32
    HANDLE h = CreateFileW(std::filesystem::path(g_card.path).c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return true;
    OVERLAPPED past_the_end{};
    past_the_end.OffsetHigh = 1;
    if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &past_the_end) &&
        GetLastError() == ERROR_LOCK_VIOLATION) {
        CloseHandle(h);
        return false;
    }
    g_lock = h;
#else
    int fd = open(g_card.path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return true;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK) {
        close(fd);
        return false;
    }
    g_lock = fd;
#endif
    return true;
}

// Writes the whole card beside its place and moves it there, so a full disk or a crash
// never leaves a short file, which later starts would refuse.
bool write_whole()
{
    const std::string part = g_card.path + ".part";
    std::error_code ec;
    bool ok = false;
    if (std::FILE* f = std::fopen(part.c_str(), "wb")) {
        ok = std::fwrite(g_card.image.data(), 1, g_card.image.size(), f) == g_card.image.size();
        ok = std::fclose(f) == 0 && ok;
    }
    if (ok) {
        std::filesystem::rename(part, g_card.path, ec);
        ok = !ec;
    }
    if (!ok) {
        std::filesystem::remove(part, ec);
        log("memory card: cannot write %s", g_card.path.c_str());
    }
    return ok;
}

// Writes whole sectors of the image back to the file.
bool flush(u32 offset, u32 length)
{
    std::FILE* f = std::fopen(g_card.path.c_str(), "r+b");
    std::error_code ec;
    if (!f && !std::filesystem::exists(g_card.path, ec) && !ec) {  // removed while the game ran
        card_unlock();
        if (!write_whole()) return false;
        lock_card();
        return true;
    }
    // Never truncate a card that cannot be opened: a virus scanner or a backup may hold it.
    for (int retry = 0; !f && retry < 10; retry++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        f = std::fopen(g_card.path.c_str(), "r+b");
    }
    if (!f) {
        log("memory card: cannot write %s", g_card.path.c_str());
        return false;
    }
    bool ok = std::fseek(f, long(offset), SEEK_SET) == 0 &&
              std::fwrite(&g_card.image[offset], 1, length, f) == length;
    ok = std::fflush(f) == 0 && ok;
    std::fclose(f);
    if (!ok) log("memory card: write to %s failed", g_card.path.c_str());
    return ok;
}

bool device_write(u32 block, const u8* data)
{
    std::memcpy(&g_card.image[block * kSector], data, kSector);
    return flush(block * kSector, kSector);
}

// The system area of a newly formatted card (__CARDFormatRegionAsync with a
// zero flash ID and encoding 0, the USA font).
void format_system(u8* sys, u16 cblock)
{
    std::memset(sys, 0xFF, kSector);
    u64 time = u64(xdg_OSGetTime());
    u64 rand = time;
    for (int i = 0; i < 12; i++) {
        rand = (rand * 1103515245 + 12345) >> 16;
        sys[i] = u8(rand);
        rand = ((rand * 1103515245 + 12345) >> 16) & 0x7FFF;
    }
    for (int i = 0; i < 8; i++) sys[12 + i] = u8(time >> (56 - 8 * i));
    put32(sys + 20, 0);  // SRAM counter bias
    put32(sys + 24, 0);  // SRAM language (English)
    put32(sys + 28, 0);  // DVD status
    put16(sys + 0x20, 0);
    put16(sys + 0x22, kSizeMbit);
    put16(sys + 0x24, 0);
    checksum(sys, 0x1FC, sys + 0x1FC, sys + 0x1FE);
    for (int i = 0; i < 2; i++) {
        u8* d = sys + (1 + i) * kSector;
        std::memset(d, 0xFF, kSector);
        put16(d + 0x1FFA, u16(i));
        checksum(d, kSector - 4, d + 0x1FFC, d + 0x1FFE);
    }
    for (int i = 0; i < 2; i++) {
        u8* m = sys + (3 + i) * kSector;
        std::memset(m, 0, kSector);
        put16(m + 4, u16(i));
        put16(m + 6, u16(cblock - kSystemBlocks));
        put16(m + 8, kSystemBlocks - 1);
        checksum(m + 4, kSector - 4, m, m + 2);
    }
}

bool load_image()
{
    Card& c = g_card;
    const u32 size = u32(kSizeMbit) * 1024 * 1024 / 8;
    c.cblock = u16(size / kSector);
    if (c.path.empty()) return false;
    if (std::FILE* f = std::fopen(c.path.c_str(), "rb")) {
        std::fseek(f, 0, SEEK_END);
        long n = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (n != long(size)) {
            std::fclose(f);
            log("memory card: %s is %ld bytes; only %u-byte (251-block) cards are supported", c.path.c_str(), n, size);
            return false;
        }
        c.image.resize(size);
        bool ok = std::fread(c.image.data(), 1, size, f) == size;
        std::fclose(f);
        if (!ok || !lock_card()) {
            log("memory card: %s %s", c.path.c_str(), ok ? "is in use by another running game" : "cannot be read");
            c.image.clear();
            return false;
        }
        log("memory card A: %s", c.path.c_str());
        return true;
    }
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(c.path).parent_path(), ec);
    c.image.assign(size, 0xFF);
    format_system(c.image.data(), c.cblock);
    if (!write_whole()) {
        c.image.clear();  // no card, rather than one that every save fails on
        return false;
    }
    lock_card();
    log("memory card A: formatted new card %s", c.path.c_str());
    return true;
}

// ---- the SDK's file system steps, synchronous -------------------------------

s32 get_control(s32 chan)
{
    if (chan != 0) return chan == 1 ? kNoCard : kFatal;
    if (!g_card.attached) return kNoCard;
    if (g_card.result == kBusy) return kBusy;
    return kReady;
}

// The SDK dereferences the current directory and block map; with a card that
// failed to mount they are unset, and the port reports BROKEN instead.
s32 get_fs(s32 chan)
{
    s32 r = get_control(chan);
    if (r == kReady && (g_card.dir < 0 || g_card.fat < 0)) return kBroken;
    return r;
}

s32 put(s32 result)
{
    g_card.result = result;
    return result;
}

void deliver(u32 callback, s32 chan, s32 result)
{
    if (callback) defer([=] { call<void>(callback, u32(chan), u32(result)); });
}

// Starts and completes an async request: the API returns READY and the result
// code and callback report the outcome.
s32 finish(s32 chan, s32 result, u32 callback)
{
    put(result);
    deliver(callback, chan, result);
    return kReady;
}

s32 update_dir()
{
    Card& c = g_card;
    u8* d = c.cur_dir();
    put16(d + 0x1FFA, u16(be16(d + 0x1FFA) + 1));
    checksum(d, kSector - 4, d + 0x1FFC, d + 0x1FFE);
    if (!device_write(1 + c.dir, d)) return kIoError;
    int other = c.dir ^ 1;
    std::memcpy(c.w(1 + other), d, kSector);
    c.dir = other;
    return kReady;
}

s32 update_fat()
{
    Card& c = g_card;
    u8* m = c.cur_fat();
    put16(m + 4, u16(be16(m + 4) + 1));
    checksum(m + 4, kSector - 4, m, m + 2);
    if (!device_write(3 + c.fat, m)) return kIoError;
    int other = c.fat ^ 1;
    std::memcpy(c.w(3 + other), m, kSector);
    c.fat = other;
    return kReady;
}

s32 alloc_blocks(u32 count, u16* start)
{
    Card& c = g_card;
    if (c.fat_at(3) < count) return kInsSpace;
    c.set_fat(3, u16(c.fat_at(3) - count));
    u16 first = 0xFFFF, prev = 0, block = c.fat_at(4), seen = 0;
    while (count > 0) {
        if (c.cblock - kSystemBlocks < ++seen) return kBroken;
        block++;
        if (!c.valid_block(block)) block = kSystemBlocks;
        if (c.fat_at(block) == 0) {
            if (first == 0xFFFF) first = block;
            else c.set_fat(prev, block);
            prev = block;
            c.set_fat(block, 0xFFFF);
            count--;
        }
    }
    c.set_fat(4, block);
    *start = first;
    return update_fat();
}

s32 free_blocks(u16 block)
{
    Card& c = g_card;
    while (block != 0xFFFF) {
        if (!c.valid_block(block)) return kBroken;
        u16 next = c.fat_at(block);
        c.set_fat(block, 0);
        c.set_fat(3, u16(c.fat_at(3) + 1));
        block = next;
    }
    return update_fat();
}

s32 access(const u8* e)
{
    if (e[kEntGame] == 0xFF) return kNoFile;
    if (std::memcmp(e + kEntGame, g_card.game, 4) == 0 && std::memcmp(e + kEntCompany, g_card.company, 2) == 0)
        return kReady;
    return kNoPerm;
}

s32 writable(const u8* e)
{
    s32 r = access(e);
    if (r == kNoPerm) {
        static const u8 none[6] = {};
        u8 perm = e[kEntPerm] & kPermMask;
        if ((perm & 0x20) && std::memcmp(e + kEntGame, none, 6) == 0) return kReady;
        if ((perm & 0x40) && std::memcmp(e + kEntGame, none, 4) == 0 &&
            std::memcmp(e + kEntCompany, g_card.company, 2) == 0)
            return kReady;
    }
    return r;
}

s32 readable(const u8* e)
{
    s32 r = writable(e);
    return r == kNoPerm && (e[kEntPerm] & 0x04) ? kReady : r;
}

bool same_name(const u8* e, const std::string& name)
{
    for (u32 i = 0; i < 32; i++) {
        char c1 = char(e[kEntName + i]), c2 = i < name.size() ? name[i] : '\0';
        if (c1 != c2) return false;
        if (c2 == '\0') return true;
    }
    return name.size() <= 32;
}

s32 file_no(const std::string& name, s32* no)
{
    for (u32 i = 0; i < kMaxFile; i++) {
        const u8* e = g_card.ent(i);
        if (access(e) < 0) continue;
        if (same_name(e, name)) {
            *no = s32(i);
            return kReady;
        }
    }
    return kNoFile;
}

// VerifyID/VerifyDir/VerifyFAT on the work area just read. Reports the copy
// to repair (-1 if none); more than one damaged copy is BROKEN.
s32 verify(int* bad_dir, int* bad_fat)
{
    Card& c = g_card;
    u8 sum[2], inv[2];
    u8* id = c.w(0);
    checksum(id, 0x1FC, sum, inv);
    if (std::memcmp(id + 0x1FC, sum, 2) || std::memcmp(id + 0x1FE, inv, 2)) return kBroken;
    if (be16(id + 0x24) != 0) return kEncoding;

    int errors = 0;
    *bad_dir = *bad_fat = -1;
    for (int i = 0; i < 2; i++) {
        u8* d = c.w(1 + i);
        checksum(d, kSector - 4, sum, inv);
        if (std::memcmp(d + 0x1FFC, sum, 2) || std::memcmp(d + 0x1FFE, inv, 2)) errors++, *bad_dir = i;
    }
    for (int i = 0; i < 2; i++) {
        u8* m = c.w(3 + i);
        checksum(m + 4, kSector - 4, sum, inv);
        bool bad = std::memcmp(m, sum, 2) || std::memcmp(m + 2, inv, 2);
        if (!bad) {
            u16 free = 0;
            for (u32 b = kSystemBlocks; b < c.cblock; b++)
                if (be16(m + 2 * b) == 0) free++;
            bad = free != be16(m + 6);
        }
        if (bad) errors++, *bad_fat = i;
    }
    if (errors > 1) return kBroken;

    // The current copy is the older one, or the damaged one; it takes the
    // other copy's contents.
    auto pick = [&](u32 base, u32 code_at, int bad) {
        int cur = bad;
        if (cur < 0) {
            s16 a = s16(be16(c.w(base) + code_at)), b = s16(be16(c.w(base + 1) + code_at));
            cur = s16(a - b) < 0 ? 0 : 1;
        }
        std::memcpy(c.w(base + cur), c.w(base + (cur ^ 1)), kSector);
        return cur;
    };
    c.dir = pick(1, 0x1FFA, *bad_dir);
    c.fat = pick(3, 4, *bad_fat);
    return errors ? kBroken : kReady;
}

// CARDCheckExAsync's block-chain audit.
s32 check_chains()
{
    Card& c = g_card;
    std::vector<u8> map(c.cblock, 0);
    for (u32 no = 0; no < kMaxFile; no++) {
        const u8* e = c.ent(no);
        if (e[kEntGame] == 0xFF) continue;
        u16 block = be16(e + kEntStart), count = 0, length = be16(e + kEntLength);
        for (; block != 0xFFFF && count < length; block = c.fat_at(block), count++)
            if (!c.valid_block(block) || 1 < ++map[block]) return kBroken;
        if (count != length || block != 0xFFFF) return kBroken;
    }
    bool orphan = false;
    u16 free = 0;
    for (u32 b = kSystemBlocks; b < c.cblock; b++) {
        u16 next = c.fat_at(b);
        if (map[b] == 0) {
            if (next != 0) {
                c.set_fat(b, 0);
                orphan = true;
            }
            free++;
        } else if (!c.valid_block(next) && next != 0xFFFF) {
            return kBroken;
        }
    }
    if (free != c.fat_at(3)) {
        c.set_fat(3, free);
        orphan = true;
    }
    return orphan ? 1 : kReady;
}

// __CARDSeek
s32 seek(u32 fi, s32 length, s32 offset)
{
    Card& c = g_card;
    u32 block = rd16(fi + kFiBlock);
    s32 cur = s32(rd32(fi + kFiOffset));
    if (!c.valid_block(block) || s32(c.cblock * kSector) <= cur) return kFatal;
    const u8* e = c.ent(rd32(fi + kFiFileNo));
    s32 size = s32(be16(e + kEntLength) * kSector);
    if (size <= offset || size < offset + length) return kLimit;
    wr32(fi + kFiLength, u32(length));
    if (offset < cur) {
        cur = 0;
        block = be16(e + kEntStart);
        if (!c.valid_block(block)) return kBroken;
    }
    while (cur < s32(u32(offset) & ~(kSector - 1))) {
        cur += kSector;
        block = c.fat_at(block);
        if (!c.valid_block(block)) return kBroken;
    }
    wr32(fi + kFiOffset, u32(offset));
    wr16(fi + kFiBlock, u16(block));
    return kReady;
}

void stat_offsets(const u8* e, u32 stat)
{
    u32 offset = be32(e + kEntIconAddr);
    if (offset == 0xFFFFFFFF) {
        wr8(stat + 0x2E, 0);
        wr16(stat + 0x34, 0);
        wr16(stat + 0x36, 0);
        offset = 0;
    }
    switch (e[kEntBanner] & 3) {
    case 1:
        wr32(stat + 0x3C, offset);
        offset += 96 * 32;
        wr32(stat + 0x40, offset);
        offset += 512;
        break;
    case 2:
        wr32(stat + 0x3C, offset);
        offset += 2 * 96 * 32;
        wr32(stat + 0x40, 0xFFFFFFFF);
        break;
    default:
        wr32(stat + 0x3C, 0xFFFFFFFF);
        wr32(stat + 0x40, 0xFFFFFFFF);
        break;
    }
    bool tlut = false;
    u16 formats = be16(e + kEntIconFormat);
    for (int i = 0; i < 8; i++) {
        switch ((formats >> (2 * i)) & 3) {
        case 1:
            wr32(stat + 0x44 + 4 * i, offset);
            offset += 32 * 32;
            tlut = true;
            break;
        case 2:
            wr32(stat + 0x44 + 4 * i, offset);
            offset += 2 * 32 * 32;
            break;
        default:
            wr32(stat + 0x44 + 4 * i, 0xFFFFFFFF);
            break;
        }
    }
    if (tlut) {
        wr32(stat + 0x64, offset);
        offset += 512;
    } else {
        wr32(stat + 0x64, 0xFFFFFFFF);
    }
    wr32(stat + 0x68, offset);
}

u32 seconds_since_2000() { return u32(u64(xdg_OSGetTime()) / kTimerClock); }

// Moves `length` bytes along the file's block chain from fileInfo's position.
template <class Step>
s32 walk(u32 fi, u32 length, Step step)
{
    Card& c = g_card;
    u32 done = 0;
    while (done < length) {
        u32 offset = rd32(fi + kFiOffset), block = rd16(fi + kFiBlock);
        u32 in = offset & (kSector - 1);
        u32 n = std::min(length - done, kSector - in);
        step(block * kSector + in, done, n);
        done += n;
        if (done < length) {
            u32 next = c.fat_at(block);
            if (!c.valid_block(next)) return kBroken;
            wr32(fi + kFiOffset, (offset & ~(kSector - 1)) + kSector);
            wr16(fi + kFiBlock, u16(next));
        }
    }
    wr32(fi + kFiLength, 0);
    return kReady;
}
} // namespace

// ---- the CARD API ------------------------------------------------------------

void xdh::card_set_path(const std::string& path) { g_card.path = path; }

void xdh::card_unlock()
{
#ifdef _WIN32
    if (g_lock != INVALID_HANDLE_VALUE) CloseHandle(g_lock);
    g_lock = INVALID_HANDLE_VALUE;
#else
    if (g_lock >= 0) close(g_lock);
    g_lock = -1;
#endif
}

XDG void xdg_CARDInit()
{
    g_card.attached = false;
    g_card.result = kNoCard;
    // DVDGetCurrentDiskID: the disc header at the start of MEM1.
    for (int i = 0; i < 4; i++) g_card.game[i] = rd8(0x80000000u + i);
    for (int i = 0; i < 2; i++) g_card.company[i] = rd8(0x80000004u + i);
    if (!g_card.path.empty() && g_card.image.empty() && !load_image()) g_card.path.clear();
    if (g_card.path.empty()) log("memory card A: none inserted");
}

XDG s32 xdg_CARDProbeEx(u32 chan, u32 mem_size, u32 sector_size)
{
    if (s32(chan) < 0 || chan >= 2) return kFatal;
    if (chan != 0 || g_card.image.empty()) return kNoCard;
    if (mem_size) wr32(mem_size, kSizeMbit);
    if (sector_size) wr32(sector_size, kSector);
    return kReady;
}

XDG s32 xdg_CARDGetResultCode(u32 chan)
{
    if (chan >= 2) return kFatal;
    return chan == 0 ? g_card.result : kNoCard;
}

XDG s32 xdg_CARDMountAsync(u32 chan, u32 work_area, u32 detach, u32 attach)
{
    if (chan >= 2) return kFatal;
    if (chan != 0 || g_card.image.empty()) return kNoCard;
    Card& c = g_card;
    if (c.result == kBusy) return kBusy;
    c.work = work_area;
    c.detach = detach;
    c.attached = true;
    c.dir = c.fat = -1;
    std::memcpy(host(work_area), c.image.data(), kSystemBlocks * kSector);
    int bad_dir, bad_fat;
    s32 r = verify(&bad_dir, &bad_fat);
    if (r < 0) c.dir = c.fat = -1;  // CARDCheck repairs a single damaged copy
    return finish(0, r, attach);
}

XDG s32 xdg_CARDUnmount(u32 chan)
{
    s32 r = get_control(s32(chan));
    if (r < 0) return r;
    g_card.attached = false;
    g_card.result = kNoCard;
    return kReady;
}

XDG s32 xdg_CARDCheckAsync(u32 chan, u32 callback)
{
    s32 r = get_control(s32(chan));
    if (r < 0) return r;
    Card& c = g_card;
    std::memcpy(host(c.work), c.image.data(), kSystemBlocks * kSector);
    int bad_dir, bad_fat;
    r = verify(&bad_dir, &bad_fat);
    if (r == kBroken && c.dir >= 0) r = kReady;  // one damaged copy: repair it
    if (r < 0) {
        c.dir = c.fat = -1;
        return finish(0, r, callback);
    }
    s32 orphan = check_chains();
    if (orphan < 0) r = orphan;
    else if (bad_dir >= 0) r = update_dir();
    else if (bad_fat >= 0 || orphan) r = update_fat();
    return finish(0, r, callback);
}

XDG s32 xdg_CARDFormatAsync(u32 chan, u32 callback)
{
    s32 r = get_control(s32(chan));
    if (r < 0) return r;
    Card& c = g_card;
    format_system(host(c.work), c.cblock);
    for (u32 b = 0; b < kSystemBlocks && r == kReady; b++)
        if (!device_write(b, c.w(b))) r = kIoError;
    c.dir = 0;
    c.fat = 0;
    std::memcpy(c.w(1), c.w(2), kSector);
    std::memcpy(c.w(3), c.w(4), kSector);
    log("memory card A: formatted");
    return finish(0, r, callback);
}

XDG s32 xdg_CARDFreeBlocks(u32 chan, u32 bytes_free, u32 files_free)
{
    s32 r = get_control(s32(chan));
    if (r < 0) return r;
    Card& c = g_card;
    if (c.dir < 0 || c.fat < 0) return put(kBroken);
    if (bytes_free) wr32(bytes_free, kSector * c.fat_at(3));
    if (files_free) {
        u32 n = 0;
        for (u32 i = 0; i < kMaxFile; i++)
            if (c.ent(i)[kEntName] == 0xFF) n++;
        wr32(files_free, n);
    }
    return put(kReady);
}

XDG s32 xdg_CARDGetSerialNo(u32 chan, u32 serial)
{
    if (chan >= 2) return kFatal;
    s32 r = get_control(s32(chan));
    if (r < 0) return r;
    const u8* id = g_card.w(0);
    u64 code = 0;
    for (int i = 0; i < 4; i++) {
        u64 v = 0;
        for (int b = 0; b < 8; b++) v = v << 8 | id[8 * i + b];
        code ^= v;
    }
    wr32(serial, u32(code >> 32));
    wr32(serial + 4, u32(code));
    return put(kReady);
}

XDG s32 xdg_CARDFastOpen(u32 chan, u32 file_no, u32 fi)
{
    if (file_no >= kMaxFile) return kFatal;
    wr32(fi + kFiChan, 0xFFFFFFFF);
    s32 r = get_fs(s32(chan));
    if (r < 0) return r;
    const u8* e = g_card.ent(file_no);
    r = readable(e);
    if (r >= 0) {
        if (!g_card.valid_block(be16(e + kEntStart))) {
            r = kBroken;
        } else {
            wr32(fi + kFiChan, chan);
            wr32(fi + kFiFileNo, file_no);
            wr32(fi + kFiOffset, 0);
            wr16(fi + kFiBlock, be16(e + kEntStart));
        }
    }
    return put(r);
}

XDG void xdg_CARDClose(u32 fi)
{
    if (get_control(s32(rd32(fi + kFiChan))) < 0) return;
    wr32(fi + kFiChan, 0xFFFFFFFF);
    put(kReady);
}

// Requests finish before the game can cancel them.
XDG void xdg_CARDCancel(u32) {}

XDG s32 xdg_CARDCreateAsync(u32 chan, u32 name_addr, u32 size, u32 fi, u32 callback)
{
    std::string name = guest_string(name_addr, 64);
    if (name.size() > 32) return kNameTooLong;
    s32 r = get_fs(s32(chan));
    if (r < 0) return r;
    Card& c = g_card;
    if (size == 0 || size % kSector) return put(kFatal);
    u32 free_no = 0xFFFF;
    for (u32 i = 0; i < kMaxFile; i++) {
        const u8* e = c.ent(i);
        if (e[kEntGame] == 0xFF) {
            if (free_no == 0xFFFF) free_no = i;
        } else if (std::memcmp(e + kEntGame, c.game, 4) == 0 && std::memcmp(e + kEntCompany, c.company, 2) == 0 &&
                   same_name(e, name)) {
            return put(kExist);
        }
    }
    if (free_no == 0xFFFF) return put(kNoEnt);
    if (kSector * c.fat_at(3) < size) return put(kInsSpace);
    u8* e = c.ent(free_no);
    put16(e + kEntLength, u16(size / kSector));
    std::memset(e + kEntName, 0, 32);
    std::memcpy(e + kEntName, name.data(), name.size());
    wr32(fi + kFiChan, chan);
    wr32(fi + kFiFileNo, free_no);
    u16 start = 0xFFFF;
    r = alloc_blocks(size / kSector, &start);
    if (r < 0) return put(r);
    e = c.ent(free_no);  // the directory copy is unchanged by the block map update
    std::memcpy(e + kEntGame, c.game, 4);
    std::memcpy(e + kEntCompany, c.company, 2);
    e[kEntPerm] = 4;
    e[kEntCopy] = 0;
    put16(e + kEntStart, start);
    e[kEntBanner] = 0;
    put32(e + kEntIconAddr, 0xFFFFFFFF);
    put16(e + kEntIconFormat, 0);
    put16(e + kEntIconSpeed, 1);  // CARDSetIconSpeed(ent, 0, CARD_STAT_SPEED_FAST)
    put32(e + kEntComment, 0xFFFFFFFF);
    wr32(fi + kFiOffset, 0);
    wr16(fi + kFiBlock, start);
    put32(e + kEntTime, seconds_since_2000());
    return finish(s32(chan), update_dir(), callback);
}

XDG s32 xdg_CARDDeleteAsync(u32 chan, u32 name_addr, u32 callback)
{
    s32 r = get_fs(s32(chan));
    if (r < 0) return r;
    Card& c = g_card;
    s32 no = 0;
    r = file_no(guest_string(name_addr, 64), &no);
    if (r < 0) return put(r);
    u8* e = c.ent(u32(no));
    u16 start = be16(e + kEntStart);
    std::memset(e, 0xFF, kDirEntry);
    r = update_dir();
    if (r >= 0) r = free_blocks(start);
    return finish(s32(chan), r, callback);
}

XDG s32 xdg_CARDReadAsync(u32 fi, u32 buf, u32 length, u32 offset, u32 callback)
{
    if ((offset & 0x1FF) || (length & 0x1FF)) return kFatal;
    s32 chan = s32(rd32(fi + kFiChan));
    s32 r = get_fs(chan);
    if (r < 0) return r;
    r = seek(fi, s32(length), s32(offset));
    if (r < 0) return put(r);
    r = readable(g_card.ent(rd32(fi + kFiFileNo)));
    if (r < 0) return put(r);
    r = walk(fi, length, [&](u32 at, u32 done, u32 n) { std::memcpy(host(buf + done), &g_card.image[at], n); });
    return finish(chan, r, callback);
}

XDG s32 xdg_CARDWriteAsync(u32 fi, u32 buf, u32 length, u32 offset, u32 callback)
{
    s32 chan = s32(rd32(fi + kFiChan));
    s32 r = get_fs(chan);
    if (r < 0) return r;
    r = seek(fi, s32(length), s32(offset));
    if (r < 0) return put(r);
    if ((offset % kSector) || (length % kSector)) return put(kFatal);
    u8* e = g_card.ent(rd32(fi + kFiFileNo));
    r = writable(e);
    if (r < 0) return put(r);
    bool ok = true;
    r = walk(fi, length, [&](u32 at, u32 done, u32 n) {
        std::memcpy(&g_card.image[at], host(buf + done), n);
        ok = flush(at, n) && ok;
    });
    if (r >= 0 && !ok) r = kIoError;
    if (r >= 0) {
        put32(e + kEntTime, seconds_since_2000());
        r = update_dir();
    }
    return finish(chan, r, callback);
}

XDG s32 xdg_CARDGetStatus(u32 chan, u32 file_no, u32 stat)
{
    if (file_no >= kMaxFile) return kFatal;
    s32 r = get_fs(s32(chan));
    if (r < 0) return r;
    const u8* e = g_card.ent(file_no);
    r = readable(e);
    if (r >= 0) {
        for (int i = 0; i < 4; i++) wr8(stat + 0x28 + i, e[kEntGame + i]);
        for (int i = 0; i < 2; i++) wr8(stat + 0x2C + i, e[kEntCompany + i]);
        wr32(stat + 0x20, be16(e + kEntLength) * kSector);
        for (int i = 0; i < 32; i++) wr8(stat + i, e[kEntName + i]);
        wr32(stat + 0x24, be32(e + kEntTime));
        wr8(stat + 0x2E, e[kEntBanner]);
        wr32(stat + 0x30, be32(e + kEntIconAddr));
        wr16(stat + 0x34, be16(e + kEntIconFormat));
        wr16(stat + 0x36, be16(e + kEntIconSpeed));
        wr32(stat + 0x38, be32(e + kEntComment));
        stat_offsets(e, stat);
    }
    return put(r);
}

XDG s32 xdg_CARDSetStatusAsync(u32 chan, u32 file_no, u32 stat, u32 callback)
{
    u32 icon = rd32(stat + 0x30), comment = rd32(stat + 0x38);
    if (file_no >= kMaxFile || (icon != 0xFFFFFFFF && icon >= 512) ||
        (comment != 0xFFFFFFFF && kSector - 64 < comment % kSector))
        return kFatal;
    s32 r = get_fs(s32(chan));
    if (r < 0) return r;
    u8* e = g_card.ent(file_no);
    r = writable(e);
    if (r < 0) return put(r);
    e[kEntBanner] = rd8(stat + 0x2E);
    put32(e + kEntIconAddr, icon);
    put16(e + kEntIconFormat, rd16(stat + 0x34));
    put16(e + kEntIconSpeed, rd16(stat + 0x36));
    put32(e + kEntComment, comment);
    stat_offsets(e, stat);
    if (icon == 0xFFFFFFFF) put16(e + kEntIconSpeed, u16((be16(e + kEntIconSpeed) & ~3u) | 1));
    put32(e + kEntTime, seconds_since_2000());
    return finish(s32(chan), update_dir(), callback);
}

XDG s32 xdg_CARDGetAttributes(u32 chan, u32 file_no, u32 attr)
{
    if (file_no >= kMaxFile) return kFatal;
    s32 r = get_fs(s32(chan));
    if (r < 0) return r;
    const u8* e = g_card.ent(file_no);
    r = readable(e);
    if (r == 0) wr8(attr, e[kEntPerm]);
    return put(r);
}

XDG s32 xdg_CARDSetAttributesAsync(u32 chan, u32 file_no, u8 attr, u32 callback)
{
    if (attr & ~kPermMask) return kNoPerm;
    if (file_no >= kMaxFile) return kFatal;
    s32 r = get_fs(s32(chan));
    if (r < 0) return r;
    u8* e = g_card.ent(file_no);
    r = readable(e);
    if (r < 0) return put(r);
    // __CARDSetStatusExAsync with the entry's own fields and the new permission.
    if (e[kEntName] == 0xFF || e[kEntName] == 0) return put(kFatal);
    r = writable(e);
    if (r < 0) return put(r);
    e[kEntPerm] = attr;
    return finish(s32(chan), update_dir(), callback);
}
