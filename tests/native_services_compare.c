/* Optional private-module differential check: OLD_MODULE NEW_MODULE.
 * No game input or generated code is included in this test. */
#include "moderngekko/module_abi.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <dlfcn.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned calls, mode;

static bool host(CPUState* cpu, uint32_t address) {
    assert(address == 0x800ab564u);
    ++calls;
    if (mode) {
        cpu->gpr[3] = 0x1234;
        cpu->pc = 0x81234560;
        return true;
    }
    return false;
}

static uint32_t random32(void) {
    static uint32_t state = 0x971552ab;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

int main(int argc, char** argv) {
    assert(argc == 3);
    void* libraries[2];
    const ModernGekkoModuleDesc* modules[2];
    for (unsigned i = 0; i < 2; ++i) {
        libraries[i] = dlopen(argv[i + 1], RTLD_NOW | RTLD_LOCAL);
        if (!libraries[i]) {
            puts(dlerror());
            return 1;
        }
        ModernGekkoGetModuleFn get_module =
            (ModernGekkoGetModuleFn)dlsym(libraries[i], MODERNGEKKO_GET_MODULE_SYMBOL);
        assert(get_module);
        modules[i] = get_module();
        assert(modules[i]->abi_version == MODERNGEKKO_MODULE_ABI_VERSION);
        assert(modules[i]->cpu_state_size == sizeof(CPUState));
        assert(modules[i]->cpu_abi_version == MODERNGEKKO_CPU_ABI_VERSION);
        assert(!strcmp(modules[i]->game_id, "GXXE01"));
    }
    const size_t ram_size = 24u * 1024u * 1024u;
    unsigned char* ram = calloc(1, ram_size);
    assert(ram);
    for (mode = 0; mode < 2; ++mode) {
        for (unsigned n = 0; n < 10000; ++n) {
            CPUState before = {0};
            for (unsigned i = 0; i < 32; ++i) {
                before.gpr[i] = random32();
                uint64_t bits = ((uint64_t)random32() << 32) | random32();
                memcpy(before.fpr + i, &bits, sizeof(bits));
            }
            before.ram = ram;
            before.ram_size = (uint32_t)ram_size;
            before.pc = 0x800ab564;
            // Return outside the original chunk, so both dispatches stop at
            // the routine boundary instead of continuing unrelated code.
            before.lr = 0x81234560 | (random32() & 3);
            before.downcount = 10000;
            before.cycle_budget = 10000;
            before.cr = random32();
            before.xer = random32();
            before.host_call = host;
            const uint32_t word = random32();
            ram[0xd4] = word >> 24;
            ram[0xd5] = word >> 16;
            ram[0xd6] = word >> 8;
            ram[0xd7] = word;
            CPUState after = before;
            calls = 0;
            assert(modules[0]->dispatch(&before, before.pc));
            assert(calls == 1);
            calls = 0;
            assert(modules[1]->dispatch(&after, after.pc));
            assert(calls == 1);
            if (memcmp(&before, &after, sizeof(before))) {
                printf("State mismatch mode=%u n=%u pc=%x/%x r3=%x/%x "
                       "cycles=%" PRId64 "/%" PRId64 "\n", mode, n,
                       before.pc, after.pc, before.gpr[3], after.gpr[3],
                       before.downcount, after.downcount);
                return 1;
            }
        }
    }
    puts("20000 complete CPU-state comparisons passed against original retail translation");
    free(ram);
    for (unsigned i = 0; i < 2; ++i)
        dlclose(libraries[i]);
    return 0;
}
