// Compiled with the decomp's include paths and port/include/port/mwcc_compat.h.
// Exposes the decomp's HSD archive parser to the host-side probe driver,
// which cannot include decomp headers alongside the system C++ library.
#include <game/maximum/GSAPI/baselib/archive.h>

#include "archive_probe.h"

// archive.cpp declares OSReport with C++ linkage although the SDK defines it in C;
// MWCC tolerated the mismatch. A host link needs both spellings to agree.
void OSReport(const char*, ...) {}

extern "C" int archive_probe_init(unsigned int arena_size)
{
    return xd::arena_init(arena_size) ? 0 : 1;
}

extern "C" int archive_probe_parse(unsigned char* src, unsigned int size, ArchiveProbeResult* out)
{
    static HSD_Archive archive;
    out->result = HSD_ArchiveParse(&archive, src, size);
    if (out->result != 0) return out->result;

    unsigned int data = GUEST_ADDR(archive.data);
    unsigned int data_size = archive.header.data_size;
    out->data_size = data_size;
    out->relocations = archive.header.nb_reloc;
    out->publics = archive.header.nb_public;
    out->relocations_in_data = 0;
    for (unsigned int i = 0; i < archive.header.nb_reloc; i++) {
        BE(unsigned int)* slot = (BE(unsigned int)*)(archive.data + archive.reloc_info[i].offset);
        unsigned int target = *slot;
        if (target >= data && target <= data + data_size) out->relocations_in_data++;
    }
    out->publics_resolved = 0;
    for (unsigned int i = 0; i < archive.header.nb_public; i++) {
        const char* name = archive.symbols + archive.public_info[i].symbol;
        void* address = HSD_ArchiveGetPublicAddress(&archive, name);
        if (address == archive.data + archive.public_info[i].offset) out->publics_resolved++;
        if (i == 0) {
            unsigned int n = 0;
            while (name[n] && n + 1 < sizeof(out->first_public)) { out->first_public[n] = name[n]; n++; }
            out->first_public[n] = 0;
        }
    }
    return 0;
}
