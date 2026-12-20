// Native-port probe: unpack every .fsys on the verified disc and run each
// resource through the decomp's own HSD_ArchiveParse, compiled for the host
// with retail-layout types. Checks that relocated pointers land inside each
// archive's data section and that public symbols resolve.
//
// Usage: archive_probe <extracted/GXXE01/files>
#include "archive_probe.h"
#include "port/guest.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }

// LZSS as decoded by _fsysBackgroundTaskCompressType: 4 KiB ring starting at
// 0xFEE, flag bits LSB first, 1 = literal, 0 = 12-bit position + 4-bit length.
bool lzss(const uint8_t* in, size_t in_size, uint8_t* out, size_t out_size)
{
    uint8_t ring[0x1000] = {};
    unsigned ring_pos = 0xfee;
    size_t ip = 0, op = 0;
    unsigned flags = 0;
    while (op < out_size) {
        flags >>= 1;
        if (!(flags & 0x100)) {
            if (ip >= in_size) return false;
            flags = in[ip++] | 0xff00;
        }
        if (flags & 1) {
            if (ip >= in_size) return false;
            out[op++] = ring[ring_pos++ & 0xfff] = in[ip++];
            ring_pos &= 0xfff;
        } else {
            if (ip + 1 >= in_size) return false;
            unsigned pos = in[ip] | ((in[ip + 1] & 0xf0) << 4);
            unsigned count = (in[ip + 1] & 0x0f) + 3;
            ip += 2;
            for (unsigned i = 0; i < count && op < out_size; i++) {
                uint8_t value = ring[(pos + i) & 0xfff];
                out[op++] = value;
                ring[ring_pos++] = value;
                ring_pos &= 0xfff;
            }
        }
    }
    return true;
}

struct Totals {
    unsigned resources = 0, decode_failures = 0, archives = 0, not_archives = 0;
    unsigned long long relocations = 0, relocations_ok = 0, publics = 0, publics_ok = 0;
    std::map<uint32_t, unsigned> archive_types, other_types;
    std::vector<std::string> bad;
};

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s <extracted/GXXE01/files>\n", argv[0]);
        return 2;
    }
    const uint32_t arena = 64u << 20;
    if (archive_probe_init(arena) != 0) return 1;

    std::vector<fs::path> files;
    for (auto& entry : fs::recursive_directory_iterator(argv[1]))
        if (entry.path().extension() == ".fsys") files.push_back(entry.path());
    std::sort(files.begin(), files.end());

    Totals t;
    for (const fs::path& path : files) {
        std::ifstream stream(path, std::ios::binary);
        std::vector<uint8_t> fsys((std::istreambuf_iterator<char>(stream)), {});
        if (fsys.size() < 0x44 || std::memcmp(fsys.data(), "FSYS", 4) != 0) continue;
        uint32_t count = be32(&fsys[0x0c]);
        uint32_t table = be32(&fsys[0x40]);
        for (uint32_t i = 0; i < count; i++) {
            if (table + 4 * i + 4 > fsys.size()) break;
            uint32_t header = be32(&fsys[table + 4 * i]);
            if (header + 0x24 > fsys.size()) break;
            const uint8_t* resource = &fsys[header];
            uint32_t offset = be32(resource + 0x04), expanded = be32(resource + 0x08);
            uint32_t length = be32(resource + 0x14), type = be32(resource + 0x20);
            if (offset + length > fsys.size() || expanded == 0 || expanded > arena) continue;
            t.resources++;

            // Load into the guest arena, as the game's heap allocation would.
            uint8_t* buffer = xd_port_arena_base;
            const uint8_t* stored = &fsys[offset];
            bool ok = true;
            if (length >= 16 && std::memcmp(stored, "LZSS", 4) == 0)
                ok = lzss(stored + 16, length - 16, buffer, expanded);
            else
                std::memcpy(buffer, stored, std::min(expanded, length));
            if (!ok) {
                t.decode_failures++;
                continue;
            }

            // The game only parses HSD archives. Other formats can also start
            // with their own size, so require a consistent HSD layout first.
            bool hsd = expanded >= 0x20 && be32(buffer) == expanded;
            if (hsd) {
                uint64_t data = be32(buffer + 4), relocs = be32(buffer + 8);
                uint64_t publics = be32(buffer + 12), externs = be32(buffer + 16);
                uint64_t tables = 0x20 + data + 4 * relocs + 8 * (publics + externs);
                hsd = tables <= expanded;
                for (uint64_t r = 0; hsd && r < relocs; r++)
                    hsd = be32(buffer + 0x20 + data + 4 * r) + 4 <= data;
            }
            if (!hsd) {
                t.not_archives++;
                t.other_types[type]++;
                continue;
            }
            ArchiveProbeResult r{};
            if (archive_probe_parse(buffer, expanded, &r) != 0) {
                t.not_archives++;
                t.other_types[type]++;
                continue;
            }
            t.archives++;
            t.archive_types[type]++;
            t.relocations += r.relocations;
            t.relocations_ok += r.relocations_in_data;
            t.publics += r.publics;
            t.publics_ok += r.publics_resolved;
            if (r.relocations_in_data != r.relocations || r.publics_resolved != r.publics)
                if (t.bad.size() < 10)
                    t.bad.push_back(path.filename().string() + "#" + std::to_string(i) + " (" + r.first_public + ")");
        }
    }

    std::printf("fsys files: %zu, resources: %u, LZSS decode failures: %u\n", files.size(), t.resources, t.decode_failures);
    std::printf("HSD archives parsed by decomp code: %u (not HSD archives: %u)\n", t.archives, t.not_archives);
    std::printf("relocations inside data: %llu / %llu\n", t.relocations_ok, t.relocations);
    std::printf("public symbols resolved: %llu / %llu\n", t.publics_ok, t.publics);
    std::printf("archive resource types:");
    for (auto& [type, n] : t.archive_types) std::printf(" %u:%u", type, n);
    std::printf("\nother resource types:");
    for (auto& [type, n] : t.other_types) std::printf(" %u:%u", type, n);
    std::printf("\n");
    for (auto& b : t.bad) std::printf("mismatch: %s\n", b.c_str());
    return t.bad.empty() && t.archives ? 0 : 1;
}
