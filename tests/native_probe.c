/* Execute a known leaf function from the locally built retail GXXE01 module. */
#include "StaticRecompABI.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char** argv)
{
    if (argc != 2) return 2;
    void* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        fprintf(stderr, "%s\n", dlerror());
        return 1;
    }
    StaticRecompGetModuleFn get_module =
        (StaticRecompGetModuleFn)dlsym(library, STATICRECOMP_GET_MODULE_SYMBOL);
    if (!get_module) return 1;
    const StaticRecompModuleDesc* module = get_module();
    if (!module || module->abi_version != STATICRECOMP_ABI_VERSION ||
        module->cpu_abi_version != GXRUNTIME_CPU_ABI_VERSION ||
        module->cpu_state_size != sizeof(CPUState) ||
        strcmp(module->game_id, "GXXE01") != 0) {
        fprintf(stderr, "Module ABI or disc identity mismatch\n");
        return 1;
    }
    /* abs, address from the XD decompilation's retail symbol map. */
    const u32 address = 0x800DE6B4u;
    const u32 inputs[] = {0, 123, 0xFFFFFF85u, 0x80000001u, 0x80000000u};
    const u32 expected[] = {0, 123, 123, 0x7FFFFFFFu, 0x80000000u};
    for (unsigned i = 0; i < sizeof(inputs) / sizeof(inputs[0]); ++i) {
        CPUState cpu = {0};
        cpu.pc = address;
        cpu.lr = 0xFFFFFFFCu;
        cpu.gpr[3] = inputs[i];
        cpu.cycle_budget = 1000;
        if (!module->dispatch(&cpu, address) || cpu.gpr[3] != expected[i] ||
            cpu.pc != cpu.lr || cpu.exception) {
            fprintf(stderr, "Native abs probe failed: input=%08X output=%08X pc=%08X\n",
                    inputs[i], cpu.gpr[3], cpu.pc);
            return 1;
        }
    }
    printf("Native GXXE01 probe passed: ABI validated, 5 abs cases executed\n");
    dlclose(library);
    return 0;
}
