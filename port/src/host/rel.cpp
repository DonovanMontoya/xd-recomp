// REL module linking (OSLinkFixed/OSUnlink) for the native port.
//
// XD loads PowerPC REL modules from the disc (common.rel in common.fsys holds the
// game's data tables). Their data sections stay in guest memory and are relocated
// as the retail OS would, except that references into main.dol go through the
// port's own addresses: the link step lists every retail main.dol symbol with its
// port definition (retail_symbols.ll), so a retail address becomes the port
// address of the same object, or the call token of the same function.
//
// A REL's code cannot run natively. XD's modules only carry a prolog and an
// epilog that store relocated constants into main.dol globals, so the port runs
// that code with a small interpreter that accepts exactly the instructions it
// needs and fails by name on anything else.
#include "host.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <utility>
#include <vector>

using namespace xdh;

struct XdRetailSymbol {
    u32 address, size, function;
    void* host;
};
extern "C" const XdRetailSymbol xd_retail_symbols[];
extern "C" const u32 xd_retail_symbol_count;

namespace {

// OSModuleHeader (version 3) offsets.
constexpr u32 kId = 0x00, kNext = 0x04, kPrev = 0x08, kNumSections = 0x0C, kSectionInfo = 0x10, kName = 0x14,
              kVersion = 0x1C, kBssSize = 0x20, kRelOffset = 0x24, kImpOffset = 0x28, kImpSize = 0x2C,
              kPrologSection = 0x30, kEpilogSection = 0x31, kUnresolvedSection = 0x32, kBssSection = 0x33,
              kProlog = 0x34, kEpilog = 0x38, kUnresolved = 0x3C;

enum : u8 {
    R_PPC_NONE = 0,
    R_PPC_ADDR32 = 1,
    R_PPC_ADDR24 = 2,
    R_PPC_ADDR16 = 3,
    R_PPC_ADDR16_LO = 4,
    R_PPC_ADDR16_HI = 5,
    R_PPC_ADDR16_HA = 6,
    R_PPC_REL24 = 10,
    R_DOLPHIN_NOP = 201,
    R_DOLPHIN_SECTION = 202,
    R_DOLPHIN_END = 203,
};

struct Module {
    u32 info;           // guest address of the header
    u32 code[3] = {};   // absolute guest addresses of prolog, epilog, unresolved
};
std::vector<Module> g_modules;

// Port address of a retail main.dol address, or 0.
u32 retail_to_port(u32 address, bool& is_function)
{
    const XdRetailSymbol* begin = xd_retail_symbols;
    const XdRetailSymbol* end = begin + xd_retail_symbol_count;
    const XdRetailSymbol* it =
        std::upper_bound(begin, end, address, [](u32 a, const XdRetailSymbol& s) { return a < s.address; });
    if (it == begin) return 0;
    --it;
    u32 delta = address - it->address;
    if (delta >= std::max<u32>(it->size, 1)) return 0;
    is_function = it->function != 0;
    if (is_function) return delta ? 0 : xd_fn_token(it->host);
    return *static_cast<const u32*>(it->host) + delta;
}

u32 section_address(u32 info, u32 section)
{
    u32 table = rd32(info + kSectionInfo);
    return rd32(table + section * 8) & ~1u;
}

void relocate(u32 info, u32 module_id, u32 relocations)
{
    const u32 self = rd32(info + kId);
    u32 at = 0;  // address being patched
    for (u32 r = relocations;; r += 8) {
        const u16 offset = rd16(r);
        const u8 type = rd8(r + 2), section = rd8(r + 3);
        const u32 addend = rd32(r + 4);
        if (type == R_DOLPHIN_END) return;
        if (type == R_DOLPHIN_SECTION) {
            at = section_address(info, section);
            continue;
        }
        at += offset;
        if (type == R_DOLPHIN_NOP || type == R_PPC_NONE) continue;

        u32 value;
        if (module_id == 0) {
            bool is_function = false;
            value = retail_to_port(addend, is_function);
            if (!value)
                fatal("REL module %u: reference to main.dol 0x%08x has no port definition", self, addend);
            if (is_function && type != R_PPC_ADDR32)
                fatal("REL module %u: relocation type %u to main.dol function 0x%08x", self, type, addend);
        } else if (module_id == self) {
            value = section_address(info, section) + addend;
        } else {
            fatal("REL module %u imports module %u, which the port does not link", self, module_id);
        }
        switch (type) {
        case R_PPC_ADDR32: wr32(at, value); break;
        case R_PPC_ADDR16_LO: wr16(at, u16(value)); break;
        case R_PPC_ADDR16_HI: wr16(at, u16(value >> 16)); break;
        case R_PPC_ADDR16_HA: wr16(at, u16((value + 0x8000) >> 16)); break;
        case R_PPC_ADDR16: wr16(at, u16(value)); break;
        default: fatal("REL module %u: unsupported relocation type %u", self, type);
        }
    }
}

// Runs REL code that only moves constants into memory. Supported: addi/li, addis/lis,
// lwz, stw, stwu, or (mr) and blr. Anything else is reported by name.
void run_rel_code(u32 module, u32 pc)
{
    u32 r[32] = {};
    r[1] = xd_guest_sp;
    for (u32 steps = 0; steps < 1u << 20; steps++, pc += 4) {
        const u32 op = rd32(pc);
        const u32 primary = op >> 26, d = (op >> 21) & 31, a = (op >> 16) & 31;
        const s32 simm = s16(op & 0xFFFF);
        auto base = [&] { return a ? r[a] : 0u; };
        switch (primary) {
        case 14: r[d] = base() + u32(simm); continue;                     // addi
        case 15: r[d] = base() + (u32(op & 0xFFFF) << 16); continue;      // addis
        case 32: r[d] = rd32(r[a] + u32(simm)); continue;                 // lwz
        case 36:                                                          // stw
            if (std::getenv("XD_REL_TRACE")) log("REL %u: [0x%08x] = 0x%08x", module, base() + u32(simm), r[d]);
            wr32(base() + u32(simm), r[d]);
            continue;
        case 37: wr32(r[a] + u32(simm), r[d]); r[a] += u32(simm); continue;  // stwu
        case 31:
            if (((op >> 1) & 0x3FF) == 444 && !(op & 1)) {                // or (mr)
                r[a] = r[d] | r[(op >> 11) & 31];
                continue;
            }
            break;
        case 19:
            if (op == 0x4E800020) return;                                 // blr
            break;
        default: break;
        }
        fatal("REL module %u: instruction 0x%08x at 0x%08x is outside the port's REL interpreter", module, op, pc);
    }
    fatal("REL module %u: code at 0x%08x did not return", module, pc);
}

// REL prolog/epilog/unresolved entry points: the guest calls these through tokens.
template <int Slot, int Kind>
XD_GUEST_ABI void rel_thunk()
{
    if (Slot >= int(g_modules.size())) fatal("REL thunk %d without a module", Slot);
    const Module& m = g_modules[Slot];
    run_rel_code(rd32(m.info + kId), m.code[Kind]);
}

constexpr int kMaxModules = 8;
template <int... Slots>
constexpr auto thunk_table(std::integer_sequence<int, Slots...>)
{
    return std::array<std::array<void (XD_GUEST_ABI *)(), 3>, sizeof...(Slots)>{
        {{&rel_thunk<Slots, 0>, &rel_thunk<Slots, 1>, &rel_thunk<Slots, 2>}...}};
}
const auto kThunks = thunk_table(std::make_integer_sequence<int, kMaxModules>{});

} // namespace

XDG u32 xdg_OSLinkFixed(u32 info, u32 bss)
{
    if (rd32(info + kVersion) < 3) fatal("OSLinkFixed: REL version %u", rd32(info + kVersion));
    const u32 id = rd32(info + kId);
    // Offsets become absolute, as OSLink leaves them.
    wr32(info + kSectionInfo, rd32(info + kSectionInfo) + info);
    wr32(info + kName, rd32(info + kName) ? rd32(info + kName) + info : 0);
    wr32(info + kRelOffset, rd32(info + kRelOffset) + info);
    wr32(info + kImpOffset, rd32(info + kImpOffset) + info);
    const u32 sections = rd32(info + kSectionInfo), count = rd32(info + kNumSections);
    for (u32 i = 1; i < count; i++) {
        u32 offset = rd32(sections + i * 8), size = rd32(sections + i * 8 + 4);
        if (offset) {
            wr32(sections + i * 8, offset + info);
        } else if (size) {  // the bss section
            std::memset(host(bss), 0, size);
            wr32(sections + i * 8, bss);
            wr8(info + kBssSection, u8(i));
        }
    }
    const u32 imports = rd32(info + kImpOffset), import_size = rd32(info + kImpSize);
    for (u32 i = 0; i < import_size; i += 8) {
        const u32 module_id = rd32(imports + i), relocations = rd32(imports + i + 4) + info;
        wr32(imports + i + 4, relocations);
        relocate(info, module_id, relocations);
    }

    size_t slot = g_modules.size();
    for (size_t i = 0; i < g_modules.size(); i++)
        if (g_modules[i].info == 0) slot = i;
    if (slot == g_modules.size()) {
        if (slot >= size_t(kMaxModules)) fatal("OSLinkFixed: more than %d REL modules", kMaxModules);
        g_modules.push_back({});
    }
    Module& m = g_modules[slot];
    m.info = info;
    static const u32 kEntry[3] = {kProlog, kEpilog, kUnresolved};
    static const u32 kEntrySection[3] = {kPrologSection, kEpilogSection, kUnresolvedSection};
    for (int k = 0; k < 3; k++) {
        const u8 section = rd8(info + kEntrySection[k]);
        if (!section) continue;
        m.code[k] = section_address(info, section) + rd32(info + kEntry[k]);
        wr32(info + kEntry[k], xd_fn_token(reinterpret_cast<void*>(kThunks[slot][k])));
    }
    log("OSLinkFixed: REL module %u at 0x%08x (%u sections) linked", id, info, count);
    return 1;
}

XDG u32 xdg_OSUnlink(u32 info)
{
    for (Module& m : g_modules)
        if (m.info == info) {
            m = Module{};
            return 1;
        }
    return 0;
}
