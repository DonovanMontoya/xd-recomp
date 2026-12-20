// Guest-side half of the guest-model archive probe. Compiled like decomp code
// (as C, like archive.cpp itself): Clang for powerpc-unknown-eabi with the unmodified decomp headers, then
// lowered to host code by xdlower. The host driver calls archive_probe_guest
// with guest addresses and reads the result block from guest memory.
#include <game/maximum/GSAPI/baselib/archive.h>

typedef struct GuestProbeResult {
    int result;
    unsigned int data_size;
    unsigned int relocations;
    unsigned int relocations_in_data;
    unsigned int publics;
    unsigned int publics_resolved;
    char first_public[48];
} GuestProbeResult;

static HSD_Archive archive;

int archive_probe_guest(unsigned char* src, unsigned int size, GuestProbeResult* out)
{
    out->result = HSD_ArchiveParse(&archive, src, size);
    if (out->result != 0) return out->result;

    unsigned int data = (unsigned int)archive.data;
    unsigned int data_size = archive.header.data_size;
    out->data_size = data_size;
    out->relocations = archive.header.nb_reloc;
    out->publics = archive.header.nb_public;
    out->relocations_in_data = 0;
    for (unsigned int i = 0; i < archive.header.nb_reloc; i++) {
        unsigned int target = *(unsigned int*)(archive.data + archive.reloc_info[i].offset);
        if (target >= data && target <= data + data_size) out->relocations_in_data++;
    }
    out->publics_resolved = 0;
    for (unsigned int i = 0; i < archive.header.nb_public; i++) {
        const char* name = archive.symbols + archive.public_info[i].symbol;
        void* address = HSD_ArchiveGetPublicAddress(&archive, name);
        if (address == archive.data + archive.public_info[i].offset) out->publics_resolved++;
        if (i == 0) {
            unsigned int n = 0;
            while (name[n] && n + 1 < sizeof(out->first_public)) {
                out->first_public[n] = name[n];
                n++;
            }
            out->first_public[n] = 0;
        }
    }
    return 0;
}
