#ifndef XD_PORT_ARCHIVE_PROBE_H
#define XD_PORT_ARCHIVE_PROBE_H

struct ArchiveProbeResult {
    int result;
    unsigned int data_size;
    unsigned int relocations;
    unsigned int relocations_in_data;
    unsigned int publics;
    unsigned int publics_resolved;
    char first_public[48];
};

/* Prepares guest memory with at least `arena_size` bytes at guest 0x80000000. */
extern "C" int archive_probe_init(unsigned int arena_size);
extern "C" int archive_probe_parse(unsigned char* src, unsigned int size, ArchiveProbeResult* out);

#endif
