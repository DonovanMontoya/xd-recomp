// xdlower: lower 32-bit big-endian PowerPC LLVM IR, compiled by Clang from the
// decomp, into host IR that keeps the retail memory model.
//
// Guest code keeps every retail data layout because Clang compiles it for
// powerpc-unknown-eabi (ILP32, big-endian, MSB-first bitfields). This tool then
// rewrites the module for the host:
//
//   * a guest pointer is an i32 guest address; host address = arena base +
//     (address - 0x80000000), wrapping in 32 bits;
//   * loads and stores byte-swap multi-byte scalars;
//   * getelementptr becomes i32 arithmetic with the PowerPC data layout;
//   * globals live in the guest arena; every defined global gets an i32 holder
//     symbol (its guest address), filled by the module's init functions;
//   * function values are tokens (xd_fn_token), and indirect calls resolve them
//     (xd_fn_host);
//   * address-taken locals move to a per-thread guest stack (xd_guest_sp);
//   * variadic functions take a trailing guest pointer to an argument area laid
//     out like the PowerPC overflow area, and va_start builds a PowerPC va_list;
//   * every guest symbol is renamed with the prefix "xdg_", so decomp MSL/SDK
//     functions never collide with the host C library;
//   * with -prepare -hooks, the hook manifest's rules let host code wrap guest
//     functions, redirect one call inside a caller, and reach static data by
//     name (applyHooks, before -O2 can inline or bind any call);
//   * a direct call through a declaration that disagrees with the callee's
//     definition (the decomp's declarations only had to satisfy MWCC) passes
//     each argument in the PowerPC register the retail code used: the
//     -signatures map, built from -list-definitions output of every unit, gives
//     the definition, and the call is adapted by register slot. Integer widths
//     follow the extension the PowerPC caller or callee performed. A call that
//     would need a value the caller never set (a missing argument, or the
//     result of a void function) fails by name.
//
// Unsupported constructs (inline asm, exceptions, atomics)
// are reported and fail the lowering instead of producing wrong code.

#include <llvm/Support/InitLLVM.h>
#include <llvm/ADT/PostOrderIterator.h>
#include <llvm/Bitcode/BitcodeWriter.h>
#include <llvm/IR/CFG.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/GetElementPtrTypeIterator.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Transforms/Utils/Cloning.h>
#include <llvm/IR/InlineAsm.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Operator.h>
#include <llvm/IR/Verifier.h>
#include <llvm/IRReader/IRReader.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Transforms/Utils/PromoteMemToReg.h>
#include <llvm/IR/Dominators.h>
#include <llvm/TargetParser/Triple.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace llvm;

static cl::opt<std::string> InputPath(cl::Positional, cl::desc("<input PowerPC .bc/.ll>"), cl::Required);
static cl::opt<std::string> OutputPath("o", cl::desc("output host .ll/.bc"), cl::Required);
static cl::opt<std::string> HostTriple("triple", cl::desc("host target triple"), cl::Required);
static cl::opt<std::string> HostLayout("datalayout", cl::desc("host data layout"), cl::Required);
static cl::opt<std::string> ModuleId("module-id", cl::desc("unique module name for init symbols"), cl::Required);
static cl::opt<std::string> SignaturesPath("signatures", cl::desc("definition signatures of every guest unit"));
static cl::opt<bool> Prepare("prepare",
                             cl::desc("promote locals and mark hardware register accesses volatile, before -O2"));
static cl::opt<bool> ListDefinitions("list-definitions",
                                     cl::desc("write this unit's external definition signatures to -o and stop"));
static cl::opt<std::string> StrongPath("strong",
                                       cl::desc("guest names with a strong definition in some unit or the host; "
                                                "this unit's mergeable copies of them are not emitted"));
static cl::opt<std::string> HooksPath("hooks", cl::desc("with -prepare: hook manifest (port/hooks.txt) whose wrap, "
                                                        "redirect and export rules are applied to this unit"));
static cl::opt<std::string> HooksReport("hooks-report",
                                        cl::desc("with -hooks: write the rules this unit applied to this file"));

namespace {

constexpr uint32_t kGuestBase = 0x80000000u;
const char* const kPrefix = "xdg_";

[[noreturn]] void fail(const Twine& message)
{
    errs() << "xdlower: " << message << "\n";
    exit(1);
}

// A lowered function signature with the integer extension each side performs.
struct HostSig {
    Type* ret = nullptr;
    char retExt = 0;  // 'z', 's' or 0
    std::vector<Type*> params;
    std::vector<char> ext;
    std::vector<bool> sret;
    std::vector<bool> unused;  // the definition never reads the parameter
    bool varArg = false;

    bool operator==(const HostSig& o) const
    {
        return ret == o.ret && retExt == o.retExt && params == o.params && ext == o.ext && sret == o.sret &&
               varArg == o.varArg;
    }
};

std::string typeToken(Type* T)
{
    if (T->isVoidTy()) return "void";
    if (T->isFloatTy()) return "float";
    if (T->isDoubleTy()) return "double";
    if (T->isIntegerTy()) return "i" + std::to_string(T->getIntegerBitWidth());
    std::string text;
    raw_string_ostream os(text);
    T->print(os);
    return os.str();
}

std::string encode(const HostSig& S)
{
    auto one = [](Type* T, char ext, bool sret, bool unused) {
        std::string t = typeToken(T);
        if (ext) t += ext;
        if (sret) t += "!";
        if (unused) t += "?";
        return t;
    };
    std::string out = one(S.ret, S.retExt, false, false) + "\t";
    for (size_t i = 0; i < S.params.size(); i++)
        out += (i ? "," : "") + one(S.params[i], S.ext[i], S.sret[i], i < S.unused.size() && S.unused[i]);
    if (S.varArg) out += S.params.empty() ? "..." : ",...";
    return out;
}

struct Reloc {
    uint64_t offset;
    Constant* target;
};

class Lowerer {
public:
    Lowerer(Module& guest) : G(guest), DL(guest.getDataLayout()), C(guest.getContext())
    {
        H = std::make_unique<Module>(guest.getName(), C);
        H->setTargetTriple(HostTriple);
        H->setDataLayout(HostLayout);
        I1 = Type::getInt1Ty(C);
        I8 = Type::getInt8Ty(C);
        I32 = Type::getInt32Ty(C);
        I64 = Type::getInt64Ty(C);
        Ptr = PointerType::get(C, 0);
        Void = Type::getVoidTy(C);
        ArenaBase = new GlobalVariable(*H, Ptr, false, GlobalValue::ExternalLinkage, nullptr, "xd_port_arena_base");
        GuestSP = new GlobalVariable(*H, I32, false, GlobalValue::ExternalLinkage, nullptr, "xd_guest_sp", nullptr,
                                     GlobalValue::InitialExecTLSModel);
        FnToken = H->getOrInsertFunction("xd_fn_token", FunctionType::get(I32, {Ptr}, false));
        FnHost = H->getOrInsertFunction("xd_fn_host", FunctionType::get(Ptr, {I32}, false));
        StaticAlloc = H->getOrInsertFunction("xd_guest_static_alloc", FunctionType::get(I32, {I32, I32}, false));
        RegisterModule = H->getOrInsertFunction("xd_guest_register_module", FunctionType::get(Void, {Ptr, Ptr}, false));
        RegisterCtor = H->getOrInsertFunction("xd_guest_register_ctor", FunctionType::get(Void, {I32, Ptr}, false));
    }

    // -list-definitions: one line per external function definition,
    // "name<TAB>ret<TAB>params", with a fourth field "weak" for mergeable copies.
    std::string definitions()
    {
        std::string out;
        for (Function& F : G)
            if (!F.isDeclaration() && !F.hasLocalLinkage() && !F.isIntrinsic())
                out += F.getName().str() + "\t" + encode(sigOf(F)) +
                       (GlobalValue::isWeakForLinker(functionLinkage(F)) ? "\tweak\n" : "\n");
        // Data definitions only report their strength: "name<TAB><TAB><TAB>data[-weak]".
        for (GlobalVariable& V : G.globals())
            if (!V.isDeclaration() && !V.hasLocalLinkage() && !V.getName().starts_with("llvm.") &&
                !(V.hasSection() && V.getSection().starts_with(".xd_fixed.")))
                out += V.getName().str() + "\t\t\t" +
                       (GlobalValue::isWeakForLinker(keepLinkage(V.getLinkage())) ? "data-weak\n" : "data\n");
        for (GlobalAlias& A : G.aliases())
            if (auto* F = dyn_cast<Function>(A.getAliasee()->stripPointerCasts()); F && !A.hasLocalLinkage())
                out += A.getName().str() + "\t" + encode(sigOf(*F)) + "\n";
        return out;
    }

    void loadStrong(const std::string& path)
    {
        auto buffer = MemoryBuffer::getFile(path);
        if (!buffer) fail("cannot read strong definitions " + path);
        SmallVector<StringRef, 0> lines;
        (*buffer)->getBuffer().split(lines, '\n', -1, false);
        for (StringRef line : lines) Strong.insert(line.trim().str());
    }

    void loadSignatures(const std::string& path)
    {
        auto buffer = MemoryBuffer::getFile(path);
        if (!buffer) fail("cannot read signatures " + path);
        SmallVector<StringRef, 0> lines;
        (*buffer)->getBuffer().split(lines, '\n', -1, false);
        for (StringRef line : lines) {
            SmallVector<StringRef, 3> f;
            line.split(f, '\t');
            if (f.size() != 3) fail("bad signature line: " + line);
            HostSig S;
            bool unusedParam = false;
            auto parse = [&](StringRef t, Type*& type, char& ext, bool& sret) {
                unusedParam = t.consume_back("?");
                sret = t.consume_back("!");
                ext = 0;
                if (t.size() > 1 && (t.back() == 'z' || t.back() == 's') && t[0] == 'i') {
                    ext = t.back();
                    t = t.drop_back();
                }
                if (t == "void") type = Void;
                else if (t == "float") type = Type::getFloatTy(C);
                else if (t == "double") type = Type::getDoubleTy(C);
                else if (t.starts_with("i")) {
                    unsigned bits = 0;
                    if (t.drop_front().getAsInteger(10, bits)) fail("bad signature type " + t + " in: " + line);
                    type = Type::getIntNTy(C, bits);
                } else fail("bad signature type " + t + " in: " + line);
            };
            bool sret;
            parse(f[1], S.ret, S.retExt, sret);
            if (!f[2].empty()) {
                SmallVector<StringRef, 8> ps;
                f[2].split(ps, ',');
                for (StringRef p : ps) {
                    if (p == "...") {
                        S.varArg = true;
                        continue;
                    }
                    Type* T;
                    char e;
                    bool r;
                    parse(p, T, e, r);
                    S.params.push_back(T);
                    S.ext.push_back(e);
                    S.sret.push_back(r);
                    S.unused.push_back(unusedParam);
                }
            }
            Definitions.emplace(f[0].str(), std::move(S));
        }
    }

    std::unique_ptr<Module> run()
    {
        declareAll();
        for (Function& F : G)
            if (!F.isDeclaration()) lowerFunction(F);
        if (!Problems.empty()) {
            for (const std::string& p : Problems) errs() << "xdlower: " << p << "\n";
            fail(Twine(unsigned(Problems.size())) + " call(s) cannot be adapted to their definitions");
        }
        emitInit();
        guestCallingConvention();
        if (verifyModule(*H, &errs())) fail("lowered module failed verification");
        return std::move(H);
    }

    // PowerPC, System V x86-64 and AAPCS64 assign integer and floating-point
    // arguments to separate register sequences, so the decomp's calls through
    // function-pointer types that disagree with the callee (fade callbacks pass
    // (u32, s32, ptr, ptr, f32 x4) to functions declared (u32, bool, f32 x4, ptr))
    // still deliver every argument. The Microsoft x64 convention assigns registers
    // by position and would not. On Windows x86-64 every guest function, every call
    // to one and every indirect call (guest function pointers) therefore uses the
    // System V convention; host code declares guest symbols with XD_GUEST_ABI.
    void guestCallingConvention()
    {
        Triple T(H->getTargetTriple());
        if (!T.isOSWindows() || T.getArch() != Triple::x86_64) return;
        auto guest = [](const Function* F) { return F->getName().starts_with("xdg_"); };
        for (Function& F : *H)
            if (guest(&F)) F.setCallingConv(CallingConv::X86_64_SysV);
        for (Function& F : *H)
            for (BasicBlock& BB : F)
                for (Instruction& I : BB)
                    if (auto* CB = dyn_cast<CallBase>(&I)) {
                        const Function* callee = CB->getCalledFunction();
                        if (callee ? guest(callee) : !CB->isInlineAsm()) CB->setCallingConv(CallingConv::X86_64_SysV);
                    }
    }

private:
    Module& G;
    const DataLayout& DL;
    LLVMContext& C;
    std::unique_ptr<Module> H;
    Type *I1, *I8, *I32, *I64, *Ptr, *Void;
    GlobalVariable *ArenaBase, *GuestSP;
    FunctionCallee FnToken, FnHost, StaticAlloc, RegisterModule, RegisterCtor;

    std::map<GlobalVariable*, GlobalVariable*> Holders;  // guest global -> i32 address holder
    // Module order of Holders and Tokens: static layout and token numbers must not
    // depend on pointer values, so a unit lowers the same way every time.
    std::vector<std::pair<GlobalVariable*, GlobalVariable*>> HolderOrder;
    std::vector<std::pair<Function*, GlobalVariable*>> TokenOrder;
    std::map<GlobalVariable*, uint32_t> Fixed;            // AT_ADDRESS globals
    std::map<Function*, Function*> Functions;            // guest function -> host function
    std::map<Function*, GlobalVariable*> Tokens;         // guest function -> i32 token holder
    std::map<GlobalAlias*, GlobalAlias*> AliasMap;       // guest function alias -> host alias
    std::vector<std::pair<uint32_t, Function*>> Ctors;   // guest static constructors
    std::map<std::string, HostSig> Definitions;          // -signatures: every unit's definitions
    std::set<std::string> Strong;                         // -strong: names with a strong definition
    std::map<Function*, HostSig> Targets;                // signature each host function is called with

    // Per-function state.
    Function* CurGuest = nullptr;
    Function* CurHost = nullptr;
    std::map<Value*, Value*> VMap;
    std::map<BasicBlock*, BasicBlock*> BMap;
    std::map<AllocaInst*, uint32_t> FrameSlots;
    std::map<CallBase*, uint32_t> CallSlots;
    Value* Frame = nullptr;
    Value* SavedSP = nullptr;

    // ---- types -------------------------------------------------------------

    Type* lower(Type* T)
    {
        if (T->isPointerTy()) return I32;
        if (auto* S = dyn_cast<StructType>(T)) {
            std::vector<Type*> elems;
            for (Type* E : S->elements()) elems.push_back(lower(E));
            return StructType::get(C, elems, S->isPacked());
        }
        if (auto* A = dyn_cast<ArrayType>(T)) return ArrayType::get(lower(A->getElementType()), A->getNumElements());
        if (auto* V = dyn_cast<VectorType>(T)) return VectorType::get(lower(V->getElementType()), V->getElementCount());
        return T;
    }

    FunctionType* lowerFn(FunctionType* FT)
    {
        std::vector<Type*> params;
        for (Type* P : FT->params()) params.push_back(lower(P));
        if (FT->isVarArg()) params.push_back(I32);
        return FunctionType::get(lower(FT->getReturnType()), params, false);
    }

    static std::string hostName(const GlobalValue& V) { return std::string(kPrefix) + V.getName().str(); }

    static char extOf(AttributeSet attrs, Type* T)
    {
        if (!T->isIntegerTy()) return 0;
        if (attrs.hasAttribute(Attribute::ZExt)) return 'z';
        if (attrs.hasAttribute(Attribute::SExt)) return 's';
        return 0;
    }

    HostSig sigOf(Function& F)
    {
        HostSig S;
        AttributeList A = F.getAttributes();
        S.ret = lower(F.getReturnType());
        S.retExt = extOf(A.getRetAttrs(), S.ret);
        for (unsigned i = 0; i < F.arg_size(); i++) {
            S.params.push_back(lower(F.getArg(i)->getType()));
            S.ext.push_back(extOf(A.getParamAttrs(i), S.params.back()));
            S.sret.push_back(A.hasParamAttr(i, Attribute::StructRet));
            S.unused.push_back(!F.isDeclaration() && F.getArg(i)->use_empty());
        }
        S.varArg = F.isVarArg();
        return S;
    }

    HostSig sigOfCall(CallBase* CB)
    {
        HostSig S;
        FunctionType* FT = CB->getFunctionType();
        S.ret = lower(FT->getReturnType());
        S.retExt = CB->hasRetAttr(Attribute::ZExt) ? 'z' : CB->hasRetAttr(Attribute::SExt) ? 's' : 0;
        if (!S.ret->isIntegerTy()) S.retExt = 0;
        for (unsigned i = 0; i < FT->getNumParams(); i++) {
            Type* T = lower(FT->getParamType(i));
            S.params.push_back(T);
            S.ext.push_back(!T->isIntegerTy() ? 0 : CB->paramHasAttr(i, Attribute::ZExt) ? 'z'
                                                    : CB->paramHasAttr(i, Attribute::SExt) ? 's' : 0);
            S.sret.push_back(CB->paramHasAttr(i, Attribute::StructRet));
        }
        S.varArg = FT->isVarArg();
        return S;
    }

    FunctionType* hostType(const HostSig& S)
    {
        std::vector<Type*> params = S.params;
        if (S.varArg) params.push_back(I32);
        return FunctionType::get(S.ret, params, false);
    }

    void applyExt(Function* N, const HostSig& S)
    {
        for (unsigned i = 0; i < S.params.size(); i++) {
            if (S.ext[i] == 'z') N->addParamAttr(i, Attribute::ZExt);
            if (S.ext[i] == 's') N->addParamAttr(i, Attribute::SExt);
        }
        if (S.retExt == 'z') N->addRetAttr(Attribute::ZExt);
        if (S.retExt == 's') N->addRetAttr(Attribute::SExt);
    }

    // ---- declarations ------------------------------------------------------

    // MWCC keeps out-of-line weak copies of inline functions and vague-linkage
    // data that other units reference by name (the decomp relies on them).
    // Clang's linkonce copies that survived guest optimization stay in the
    // host object as weak definitions instead of being discarded when unused.
    static GlobalValue::LinkageTypes keepLinkage(GlobalValue::LinkageTypes linkage)
    {
        if (linkage == GlobalValue::LinkOnceODRLinkage) return GlobalValue::WeakODRLinkage;
        if (linkage == GlobalValue::LinkOnceAnyLinkage) return GlobalValue::WeakAnyLinkage;
        return linkage;
    }

    // COFF has no weak definitions that merge: MSVC-style targets keep each
    // mergeable copy in its own any-selection comdat, as Clang does there.
    void mergeable(GlobalObject* O, bool definition)
    {
        if (!definition || !Triple(H->getTargetTriple()).isOSBinFormatCOFF()) return;
        if (!(O->hasWeakLinkage() || O->hasLinkOnceLinkage())) return;
        O->setComdat(H->getOrInsertComdat(O->getName()));
    }

    static GlobalValue::LinkageTypes functionLinkage(const Function& F)
    {
        auto linkage = F.getLinkage();
        // MWCC emits a C `inline` function in every unit that needs it and
        // merges the copies; Clang's C99 external inline definitions would
        // collide, so they get the same mergeable linkage.
        if (!F.isDeclaration() && linkage == GlobalValue::ExternalLinkage && F.hasFnAttribute(Attribute::InlineHint))
            linkage = GlobalValue::WeakODRLinkage;
        return keepLinkage(linkage);
    }

    // A mergeable copy loses to a strong definition elsewhere, as on ELF; with
    // -strong it is not emitted at all (COFF cannot merge it with a strong one).
    bool overridden(const GlobalValue& V, GlobalValue::LinkageTypes linkage) const
    {
        return !V.isDeclaration() && GlobalValue::isWeakForLinker(linkage) && Strong.count(V.getName().str());
    }

    void declareAll()
    {
        for (Function& F : G) {
            if (F.isIntrinsic()) continue;
            auto linkage = functionLinkage(F);
            // The body stays available for inlining; the strong definition is the one linked.
            if (overridden(F, linkage)) linkage = GlobalValue::AvailableExternallyLinkage;
            // A declaration takes the signature of the definition it links to,
            // and calls through it are adapted (see call()).
            HostSig S = sigOf(F);
            if (F.isDeclaration())
                if (auto it = Definitions.find(F.getName().str()); it != Definitions.end()) S = it->second;
            Function* N = Function::Create(hostType(S), linkage, hostName(F), H.get());
            N->setVisibility(F.getVisibility());
            N->setCallingConv(CallingConv::C);
            if (F.doesNotReturn()) N->setDoesNotReturn();
            N->setDoesNotThrow();
            // Unwind tables let host debuggers and the stall watchdog walk guest frames.
            if (!F.isDeclaration()) N->setUWTableKind(UWTableKind::Async);
            applyExt(N, S);
            mergeable(N, !F.isDeclaration());
            Functions[&F] = N;
            Targets[&F] = S;
        }
        for (GlobalVariable& V : G.globals()) {
            if (V.getName().starts_with("llvm.")) continue;
            if (V.isThreadLocal()) fail("thread-local guest global " + V.getName());
            // AT_ADDRESS variables (OS globals in low memory) live at a fixed
            // guest address; the decomp's dolphin/types.h names it in the
            // section ".xd_fixed.<address>" for the guest model.
            if (V.hasSection() && V.getSection().starts_with(".xd_fixed.")) {
                std::string text = V.getSection().substr(strlen(".xd_fixed.")).str();
                char* end = nullptr;
                unsigned long address = std::strtoul(text.c_str(), &end, 0);
                if (!end || *end || address > 0xffffffffull) fail("bad fixed address for " + V.getName());
                if (V.hasInitializer() && !V.getInitializer()->isNullValue())
                    fail("fixed-address global with an initializer: " + V.getName());
                Fixed[&V] = uint32_t(address);
                continue;
            }
            auto linkage = keepLinkage(V.getLinkage());
            // This unit still registers its copy's data; the holder is the strong one's.
            bool external = V.isDeclaration() || overridden(V, linkage);
            if (overridden(V, linkage)) linkage = GlobalValue::ExternalLinkage;
            Constant* init = external ? nullptr : ConstantInt::get(I32, 0);
            auto* holder = new GlobalVariable(*H, I32, false, linkage, init, hostName(V));
            holder->setVisibility(V.getVisibility());
            mergeable(holder, !external);
            Holders[&V] = holder;
            HolderOrder.push_back({&V, holder});
        }
        if (GlobalVariable* ctors = G.getGlobalVariable("llvm.global_ctors")) {
            if (auto* list = dyn_cast<ConstantArray>(ctors->getInitializer()))
                for (Use& U : list->operands()) {
                    auto* entry = cast<ConstantStruct>(U.get());
                    auto* prio = cast<ConstantInt>(entry->getOperand(0));
                    auto* fn = dyn_cast<Function>(entry->getOperand(1)->stripPointerCasts());
                    if (!fn) fail("unsupported global constructor entry");
                    Ctors.push_back({uint32_t(prio->getZExtValue()), fn});
                }
        }
        // MWCC registers static initializers by placing function pointer
        // arrays in .ctors, which __init_cpp walks in order. The guest model
        // marks those arrays used; register their entries as constructors.
        for (GlobalVariable& V : G.globals()) {
            if (V.getSection() != ".ctors" || V.isDeclaration()) continue;
            Constant* init = V.getInitializer();
            if (init->isNullValue()) continue;
            auto* list = dyn_cast<ConstantArray>(init);
            if (!list) fail(".ctors global is not a function pointer array: " + V.getName());
            for (Use& U : list->operands()) {
                if (cast<Constant>(U.get())->isNullValue()) continue;
                auto* fn = dyn_cast<Function>(U.get()->stripPointerCasts());
                if (!fn) fail(".ctors entry is not a function: " + V.getName());
                Ctors.push_back({65535u, fn});
            }
        }
        // Function aliases (Clang's C1/C2 constructor and destructor aliases).
        for (GlobalAlias& A : G.aliases()) {
            auto* target = dyn_cast<Function>(A.getAliasee()->stripPointerCasts());
            if (!target) fail("global alias " + A.getName() + " to data is not supported yet");
            auto* alias = GlobalAlias::create(Functions.at(target)->getFunctionType(),
                                              0, keepLinkage(A.getLinkage()), hostName(A), Functions.at(target), H.get());
            alias->setVisibility(A.getVisibility());
            AliasMap[&A] = alias;
        }
    }

    GlobalVariable* tokenHolder(Function* F)
    {
        auto it = Tokens.find(F);
        if (it != Tokens.end()) return it->second;
        auto* holder = new GlobalVariable(*H, I32, false, GlobalValue::PrivateLinkage, ConstantInt::get(I32, 0),
                                          "__xd_token." + F->getName());
        Tokens[F] = holder;
        TokenOrder.push_back({F, holder});
        return holder;
    }

    // ---- guest memory access ----------------------------------------------

    Value* loadInvariant(IRBuilder<>& B, Type* T, GlobalVariable* V)
    {
        LoadInst* L = B.CreateLoad(T, V);
        L->setMetadata(LLVMContext::MD_invariant_load, MDNode::get(C, {}));
        return L;
    }

    Value* hostAddress(IRBuilder<>& B, Value* guest)
    {
        Value* base = loadInvariant(B, Ptr, ArenaBase);
        Value* offset = B.CreateZExt(B.CreateSub(guest, B.getInt32(kGuestBase)), I64);
        return B.CreateGEP(I8, base, offset);
    }

    // Big-endian <-> host byte order. Odd byte counts (i24, i40, i56 from
    // merged bitfield or small-struct copies) swap in the next even width.
    Value* swap(IRBuilder<>& B, Value* V, bool loaded)
    {
        unsigned bits = V->getType()->getIntegerBitWidth();
        if (bits == 8 || bits == 1) return V;
        if (bits % 8) fail("cannot byte-swap i" + Twine(bits));
        if (bits % 16 == 0) return B.CreateUnaryIntrinsic(Intrinsic::bswap, V);
        Type* wide = IntegerType::get(C, bits + 8);
        Value* x = B.CreateZExt(V, wide);
        if (loaded) return B.CreateTrunc(B.CreateLShr(B.CreateUnaryIntrinsic(Intrinsic::bswap, x), 8), V->getType());
        return B.CreateTrunc(B.CreateUnaryIntrinsic(Intrinsic::bswap, B.CreateShl(x, 8)), V->getType());
    }

    // Volatile scalar accesses go through host helpers that serve hardware
    // registers (0xCC00xxxx: the GX write-gather pipe and MMIO) and fall back
    // to ordinary big-endian memory: xd_volatile_load<bits>(addr) returns the
    // value in host order; xd_volatile_store<bits>(addr, value) takes it so.
    FunctionCallee volatileHelper(bool store, unsigned bits)
    {
        Type* T = IntegerType::get(C, bits);
        std::string name = (store ? "xd_volatile_store" : "xd_volatile_load") + std::to_string(bits);
        return store ? H->getOrInsertFunction(name, FunctionType::get(Void, {I32, T}, false))
                     : H->getOrInsertFunction(name, FunctionType::get(T, {I32}, false));
    }

    static bool volatileWidth(unsigned bits) { return bits == 8 || bits == 16 || bits == 32 || bits == 64; }

    // A constant address in the hardware register block (0xCC000000) is a
    // register access even when the source does not say volatile.
    bool hardwareAddress(Value* pointer)
    {
        APInt offset(DL.getIndexTypeSizeInBits(pointer->getType()), 0);
        Value* base = pointer->stripAndAccumulateConstantOffsets(DL, offset, true);
        auto* E = dyn_cast<ConstantExpr>(base);
        if (!E || E->getOpcode() != Instruction::IntToPtr) return false;
        auto* address = dyn_cast<ConstantInt>(E->getOperand(0));
        if (!address) return false;
        uint64_t a = (address->getZExtValue() + offset.getSExtValue()) & 0xffffffffu;
        return a >= 0xCC000000u && a < 0xCD000000u;
    }

    Value* loadGuest(IRBuilder<>& B, Type* T, Value* guest, bool isVolatile)
    {
        Type* L = lower(T);
        if (isVolatile && (L->isIntegerTy() || L->isFloatingPointTy())) {
            unsigned bits = std::max(8u, unsigned(L->getPrimitiveSizeInBits()));
            if (!volatileWidth(bits)) fail("volatile i" + Twine(bits) + " access in " + CurGuest->getName());
            Value* v = B.CreateCall(volatileHelper(false, bits), {guest});
            if (L->isFloatingPointTy()) return B.CreateBitCast(v, L);
            return L->getIntegerBitWidth() == bits ? v : B.CreateTrunc(v, L);
        }
        Value* host = hostAddress(B, guest);
        if (L->isIntegerTy()) {
            unsigned bits = L->getIntegerBitWidth();
            if (bits == 1) {
                Value* byte = B.CreateAlignedLoad(I8, host, MaybeAlign(1), isVolatile);
                return B.CreateTrunc(byte, L);
            }
            return swap(B, B.CreateAlignedLoad(L, host, MaybeAlign(1), isVolatile), true);
        }
        if (L->isFloatingPointTy()) {
            Type* bits = IntegerType::get(C, L->getPrimitiveSizeInBits());
            return B.CreateBitCast(swap(B, B.CreateAlignedLoad(bits, host, MaybeAlign(1), isVolatile), true), L);
        }
        if (auto* S = dyn_cast<StructType>(T)) {
            Value* agg = UndefValue::get(L);
            const StructLayout* SL = DL.getStructLayout(S);
            for (unsigned i = 0; i < S->getNumElements(); i++) {
                Value* field = B.CreateAdd(guest, B.getInt32(SL->getElementOffset(i)));
                agg = B.CreateInsertValue(agg, loadGuest(B, S->getElementType(i), field, isVolatile), {i});
            }
            return agg;
        }
        if (auto* A = dyn_cast<ArrayType>(T)) {
            Value* agg = UndefValue::get(L);
            uint64_t size = DL.getTypeAllocSize(A->getElementType());
            for (unsigned i = 0; i < A->getNumElements(); i++) {
                Value* field = B.CreateAdd(guest, B.getInt32(i * size));
                agg = B.CreateInsertValue(agg, loadGuest(B, A->getElementType(), field, isVolatile), {i});
            }
            return agg;
        }
        std::string s;
        raw_string_ostream os(s);
        T->print(os);
        fail("unsupported guest load of " + os.str() + " in " + CurGuest->getName());
    }

    void storeGuest(IRBuilder<>& B, Type* T, Value* value, Value* guest, bool isVolatile)
    {
        Type* L = lower(T);
        if (isVolatile && (L->isIntegerTy() || L->isFloatingPointTy())) {
            unsigned bits = std::max(8u, unsigned(L->getPrimitiveSizeInBits()));
            if (!volatileWidth(bits)) fail("volatile i" + Twine(bits) + " access in " + CurGuest->getName());
            Type* IT = IntegerType::get(C, bits);
            Value* v = L->isFloatingPointTy() ? B.CreateBitCast(value, IT) : B.CreateZExt(value, IT);
            B.CreateCall(volatileHelper(true, bits), {guest, v});
            return;
        }
        Value* host = hostAddress(B, guest);
        if (L->isIntegerTy()) {
            if (L->getIntegerBitWidth() == 1) {
                B.CreateAlignedStore(B.CreateZExt(value, I8), host, MaybeAlign(1), isVolatile);
                return;
            }
            B.CreateAlignedStore(swap(B, value, false), host, MaybeAlign(1), isVolatile);
            return;
        }
        if (L->isFloatingPointTy()) {
            Type* bits = IntegerType::get(C, L->getPrimitiveSizeInBits());
            B.CreateAlignedStore(swap(B, B.CreateBitCast(value, bits), false), host, MaybeAlign(1), isVolatile);
            return;
        }
        if (auto* S = dyn_cast<StructType>(T)) {
            const StructLayout* SL = DL.getStructLayout(S);
            for (unsigned i = 0; i < S->getNumElements(); i++)
                storeGuest(B, S->getElementType(i), B.CreateExtractValue(value, {i}),
                           B.CreateAdd(guest, B.getInt32(SL->getElementOffset(i))), isVolatile);
            return;
        }
        if (auto* A = dyn_cast<ArrayType>(T)) {
            uint64_t size = DL.getTypeAllocSize(A->getElementType());
            for (unsigned i = 0; i < A->getNumElements(); i++)
                storeGuest(B, A->getElementType(), B.CreateExtractValue(value, {i}),
                           B.CreateAdd(guest, B.getInt32(i * size)), isVolatile);
            return;
        }
        fail("unsupported guest store in " + CurGuest->getName());
    }

    // ---- values ------------------------------------------------------------

    Value* value(Value* V, IRBuilder<>& B)
    {
        auto it = VMap.find(V);
        if (it != VMap.end()) return it->second;
        if (auto* K = dyn_cast<Constant>(V)) return constant(K, B);
        if (isa<MetadataAsValue>(V)) return V;
        std::string s;
        raw_string_ostream os(s);
        V->print(os);
        fail("value used before definition in " + CurGuest->getName() + ": " + os.str());
    }

    Value* constant(Constant* K, IRBuilder<>& B)
    {
        if (isa<ConstantPointerNull>(K)) return B.getInt32(0);
        if (isa<PoisonValue>(K)) return PoisonValue::get(lower(K->getType()));
        if (isa<UndefValue>(K)) return UndefValue::get(lower(K->getType()));
        if (auto* V = dyn_cast<GlobalVariable>(K)) {
            if (auto f = Fixed.find(V); f != Fixed.end()) return B.getInt32(f->second);
            auto it = Holders.find(V);
            if (it == Holders.end()) fail("reference to unlowered global " + V->getName());
            return loadInvariant(B, I32, it->second);
        }
        if (auto* A = dyn_cast<GlobalAlias>(K)) return constant(A->getAliasee(), B);
        if (auto* F = dyn_cast<Function>(K)) {
            if (F->isIntrinsic()) fail("address of intrinsic " + F->getName());
            return loadInvariant(B, I32, tokenHolder(F));
        }
        if (auto* E = dyn_cast<ConstantExpr>(K)) {
            Instruction* I = E->getAsInstruction();
            Value* result = translate(I, B);
            I->deleteValue();
            return result;
        }
        if (isa<ConstantAggregateZero>(K)) return Constant::getNullValue(lower(K->getType()));
        if (isa<ConstantInt>(K) || isa<ConstantFP>(K)) return K;
        if (isa<ConstantDataSequential>(K) || isa<ConstantAggregate>(K)) {
            if (lower(K->getType()) == K->getType() && !containsGlobal(K)) return K;
            Value* agg = UndefValue::get(lower(K->getType()));
            for (unsigned i = 0; i < K->getNumOperands(); i++)
                agg = B.CreateInsertValue(agg, constant(cast<Constant>(K->getOperand(i)), B), {i});
            if (auto* D = dyn_cast<ConstantDataSequential>(K)) {
                for (unsigned i = 0; i < D->getNumElements(); i++)
                    agg = B.CreateInsertValue(agg, D->getElementAsConstant(i), {i});
            }
            return agg;
        }
        std::string s;
        raw_string_ostream os(s);
        K->print(os);
        fail("unsupported constant in " + (CurGuest ? CurGuest->getName() : StringRef("init")) + ": " + os.str());
    }

    static bool containsGlobal(Constant* K)
    {
        if (isa<GlobalValue>(K) || isa<ConstantExpr>(K)) return true;
        for (Use& U : K->operands())
            if (containsGlobal(cast<Constant>(U.get()))) return true;
        return false;
    }

    Value* gep(GetElementPtrInst* I, IRBuilder<>& B)
    {
        Value* address = value(I->getPointerOperand(), B);
        for (gep_type_iterator it = gep_type_begin(I), end = gep_type_end(I); it != end; ++it) {
            Value* index = it.getOperand();
            if (StructType* S = it.getStructTypeOrNull()) {
                unsigned field = cast<ConstantInt>(index)->getZExtValue();
                uint64_t offset = DL.getStructLayout(S)->getElementOffset(field);
                if (offset) address = B.CreateAdd(address, B.getInt32(uint32_t(offset)));
                continue;
            }
            if (index->getType()->isVectorTy()) fail("vector getelementptr in " + CurGuest->getName());
            uint64_t size = DL.getTypeAllocSize(it.getIndexedType());
            if (auto* CI = dyn_cast<ConstantInt>(index)) {
                int64_t offset = CI->getSExtValue() * int64_t(size);
                if (offset) address = B.CreateAdd(address, B.getInt32(uint32_t(offset)));
                continue;
            }
            Value* scaled = B.CreateMul(B.CreateSExtOrTrunc(value(index, B), I32), B.getInt32(uint32_t(size)));
            address = B.CreateAdd(address, scaled);
        }
        return address;
    }

    // ---- calls -------------------------------------------------------------

    static uint32_t alignTo(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

    // Layout of the PowerPC overflow argument area for the variadic arguments.
    std::vector<uint32_t> varargLayout(CallBase* CB, uint32_t& size)
    {
        std::vector<uint32_t> offsets;
        size = 0;
        unsigned fixed = CB->getFunctionType()->getNumParams();
        for (unsigned i = fixed; i < CB->arg_size(); i++) {
            Type* T = CB->getArgOperand(i)->getType();
            uint32_t bytes = T->isPointerTy() ? 4 : uint32_t(DL.getTypeAllocSize(T));
            if (bytes < 4) bytes = 4;
            if (!T->isPointerTy() && !T->isIntegerTy() && !T->isFloatingPointTy())
                fail("unsupported variadic argument type in " + CurGuest->getName());
            uint32_t align = bytes >= 8 ? 8 : 4;
            size = alignTo(size, align);
            offsets.push_back(size);
            size += bytes;
        }
        return offsets;
    }

    Value* call(CallBase* CB, IRBuilder<>& B)
    {
        if (isa<InvokeInst>(CB) || isa<CallBrInst>(CB)) fail("exceptions/callbr in " + CurGuest->getName());
        if (CB->isInlineAsm()) return inlineAsm(CB, B);
        Value* calleeOp = CB->getCalledOperand()->stripPointerCasts();
        if (auto* A = dyn_cast<GlobalAlias>(calleeOp)) calleeOp = A->getAliasee()->stripPointerCasts();
        auto* callee = dyn_cast<Function>(calleeOp);
        if (callee && callee->isIntrinsic()) return intrinsic(cast<CallInst>(CB), callee, B);

        FunctionType* FT = CB->getFunctionType();
        std::vector<Value*> args;
        for (unsigned i = 0; i < FT->getNumParams(); i++) {
            Value* arg = value(CB->getArgOperand(i), B);
            if (Type* byval = CB->getParamByValType(i)) {
                // The PowerPC ABI copies byval aggregates; do it in guest memory.
                uint32_t slot = CallSlots.at(CB) + byvalOffset(CB, i);
                Value* copy = B.CreateAdd(Frame, B.getInt32(slot));
                B.CreateMemCpy(hostAddress(B, copy), MaybeAlign(1), hostAddress(B, arg), MaybeAlign(1),
                               DL.getTypeAllocSize(byval));
                arg = copy;
            }
            args.push_back(arg);
        }
        if (FT->isVarArg()) {
            uint32_t size;
            std::vector<uint32_t> offsets = varargLayout(CB, size);
            Value* area = B.getInt32(0);
            if (size) {
                area = B.CreateAdd(Frame, B.getInt32(CallSlots.at(CB)));
                for (unsigned i = FT->getNumParams(), n = 0; i < CB->arg_size(); i++, n++) {
                    Value* arg = value(CB->getArgOperand(i), B);
                    Type* T = CB->getArgOperand(i)->getType();
                    if (T->isIntegerTy() && T->getIntegerBitWidth() < 32) {
                        arg = B.CreateSExt(arg, I32);
                        T = I32;
                    }
                    storeGuest(B, T, arg, B.CreateAdd(area, B.getInt32(offsets[n])), false);
                }
            }
            args.push_back(area);
        }
        FunctionType* HT = lowerFn(FT);
        CallInst* result;
        if (callee) {
            Function* target = Functions.at(callee);
            HostSig site = sigOfCall(CB), want = Targets.at(callee);
            if (!(site == want)) return adaptCall(CB, callee, site, want, args, B);
            result = B.CreateCall(HT, target, args);
        } else {
            Value* token = value(CB->getCalledOperand(), B);
            Value* host = B.CreateCall(FnHost, {token});
            result = B.CreateCall(HT, host, args);
        }
        if (CB->doesNotReturn()) result->setDoesNotReturn();
        return result;
    }

    // Where the PowerPC SVR4 ABI passes each parameter: {class, index} with
    // class 0 = GPR r3.. (i64 in an aligned pair), 1 = FPR f1.., 2 = parameter
    // area byte offset once a class runs out of registers.
    struct Slot {
        int cls, index;
        bool operator==(const Slot& o) const { return cls == o.cls && index == o.index; }
    };

    std::vector<Slot> slots(const std::vector<Type*>& params, std::string& error)
    {
        std::vector<Slot> out;
        int g = 0, f = 0;
        uint32_t stack = 0;
        for (Type* T : params) {
            if (T->isFloatingPointTy()) {
                if (f < 8) {
                    out.push_back({1, f++});
                    continue;
                }
                // Past f8, in the parameter area in parameter order. Both
                // sides use this rule, so only the order has to agree.
                uint32_t bytes = T->isDoubleTy() ? 8 : 4;
                stack = alignTo(stack, bytes);
                out.push_back({2, int(stack)});
                stack += bytes;
                continue;
            }
            if (T == I64) {
                g += g & 1;
                if (g < 8) {
                    out.push_back({0, g});
                    g += 2;
                    continue;
                }
                g = 8;
                stack = alignTo(stack, 8);
                out.push_back({2, int(stack)});
                stack += 8;
                continue;
            }
            if (!T->isIntegerTy() || T->getIntegerBitWidth() > 32) {
                error = "parameter type " + typeToken(T);
                return {};
            }
            if (g < 8) {
                out.push_back({0, g++});
            } else {
                out.push_back({2, int(stack)});
                stack += 4;
            }
        }
        return out;
    }

    // Converts a register value between the widths two sides of a call used;
    // `ext` is the extension the side that wrote the register performed.
    Value* convertSlot(IRBuilder<>& B, Value* v, Type* to, char ext, std::string& error)
    {
        Type* from = v->getType();
        if (from == to) return v;
        if (from->isFloatingPointTy() && to->isFloatingPointTy()) return B.CreateFPCast(v, to);
        if (!from->isIntegerTy() || !to->isIntegerTy() || from == I64 || to == I64) {
            error = typeToken(from) + " passed as " + typeToken(to);
            return nullptr;
        }
        unsigned fw = from->getIntegerBitWidth(), tw = to->getIntegerBitWidth();
        if (to == I1) {
            // A CodeWarrior bool tests the low byte of its register.
            Value* low = fw > 8 ? B.CreateTrunc(v, I8) : v;
            return B.CreateICmpNE(low, ConstantInt::get(low->getType(), 0));
        }
        if (tw < fw) return B.CreateTrunc(v, to);
        if (fw == 1 || ext == 'z') return B.CreateZExt(v, to);
        if (ext == 's') return B.CreateSExt(v, to);
        error = typeToken(from) + " widened to " + typeToken(to) + " without a known extension";
        return nullptr;
    }

    // Calls through a declaration that disagrees with the callee's definition
    // are adapted by PowerPC slot; problems are collected for the whole unit.
    std::vector<std::string> Problems;

    Value* adaptCall(CallBase* CB, Function* callee, const HostSig& site, const HostSig& want,
                     std::vector<Value*>& args, IRBuilder<>& B)
    {
        auto problem = [&](const std::string& what) -> Value* {
            Problems.push_back(what + ": call to " + callee->getName().str() + " in " + CurGuest->getName().str());
            return CB->getType()->isVoidTy() ? nullptr : PoisonValue::get(lower(CB->getType()));
        };
        // Every argument the caller passes, variadic ones with the promotions
        // the PowerPC caller applied (they travel in the same registers).
        std::vector<Value*> values;
        std::vector<Type*> types;
        std::vector<char> exts;
        std::vector<bool> srets;
        unsigned fixed = CB->getFunctionType()->getNumParams();
        for (unsigned i = 0; i < CB->arg_size(); i++) {
            Value* v = i < fixed ? args[i] : value(CB->getArgOperand(i), B);
            char e = i < fixed ? site.ext[i] : 0;
            if (i >= fixed && v->getType()->isIntegerTy() && v->getType()->getIntegerBitWidth() < 32) {
                v = B.CreateSExt(v, I32);
                e = 's';
            }
            if (i >= fixed && v->getType()->isFloatTy()) v = B.CreateFPExt(v, Type::getDoubleTy(C));
            values.push_back(v);
            types.push_back(v->getType());
            exts.push_back(e);
            srets.push_back(i < fixed && site.sret[i]);
        }
        std::string error;
        auto from = slots(types, error);
        if (!error.empty()) return problem(error);
        auto to = slots(want.params, error);
        if (!error.empty()) return problem(error);
        std::vector<Value*> adapted;
        std::vector<bool> used(from.size());
        for (size_t j = 0; j < to.size(); j++) {
            auto it = std::find(from.begin(), from.end(), to[j]);
            if (it == from.end() && j < want.unused.size() && want.unused[j]) {
                // The definition never reads this register.
                adapted.push_back(PoisonValue::get(want.params[j]));
                continue;
            }
            if (it == from.end())
                return problem("passes fewer arguments than the definition reads (parameter " + std::to_string(j + 1) + ")");
            size_t i = it - from.begin();
            used[i] = true;
            // A struct-return pointer is an ordinary first argument in r3, so
            // `S f(x)` and `void f(S*, x)` agree; only the slot matters.
            if (to[j].cls == 2 && types[i]->isFloatingPointTy() && types[i] != want.params[j])
                return problem("float and double at the same parameter-area offset");
            if ((types[i] == I64) != (want.params[j] == I64)) return problem("64-bit argument mismatch");
            Value* v = convertSlot(B, values[i], want.params[j], exts[i], error);
            if (!v) return problem(error);
            adapted.push_back(v);
        }
        Value* restoreSP = nullptr;
        if (want.varArg) {
            // The definition reads the rest with va_arg, which takes each
            // class's registers in order; the overflow-area model keeps one
            // sequence, so the rest must be of a single class.
            std::vector<size_t> rest;
            int maxg = -1, maxf = -1;
            for (size_t j = 0; j < to.size(); j++) {
                if (to[j].cls == 0) maxg = std::max(maxg, to[j].index + (want.params[j] == I64 ? 1 : 0));
                if (to[j].cls == 1) maxf = std::max(maxf, to[j].index);
            }
            for (size_t i = 0; i < from.size(); i++)
                if (!used[i] && (from[i].cls == 2 || from[i].index > (from[i].cls == 1 ? maxf : maxg))) rest.push_back(i);
            bool ints = false, floats = false;
            for (size_t i : rest) (types[i]->isFloatingPointTy() ? floats : ints) = true;
            if (ints && floats) return problem("mixed integer and floating-point variadic arguments");
            uint32_t size = 0;
            std::vector<uint32_t> offsets;
            for (size_t i : rest) {
                uint32_t bytes = uint32_t(DL.getTypeAllocSize(types[i]));
                size = alignTo(size, bytes >= 8 ? 8 : 4);
                offsets.push_back(size);
                size += std::max<uint32_t>(bytes, 4);
            }
            Value* area = B.getInt32(0);
            if (size) {
                Value* sp = threadSP(B);
                restoreSP = B.CreateLoad(I32, sp);
                area = B.CreateAnd(B.CreateSub(restoreSP, B.getInt32(alignTo(size, 16))), B.getInt32(~15u));
                B.CreateStore(area, sp);
                for (size_t n = 0; n < rest.size(); n++)
                    storeGuest(B, types[rest[n]], values[rest[n]], B.CreateAdd(area, B.getInt32(offsets[n])), false);
            }
            adapted.push_back(area);
        }
        CallInst* call = B.CreateCall(hostType(want), Functions.at(callee), adapted);
        if (restoreSP) B.CreateStore(restoreSP, threadSP(B));
        for (unsigned j = 0; j < want.params.size(); j++) {
            if (want.ext[j] == 'z') call->addParamAttr(j, Attribute::ZExt);
            if (want.ext[j] == 's') call->addParamAttr(j, Attribute::SExt);
        }
        if (want.retExt == 'z') call->addRetAttr(Attribute::ZExt);
        if (want.retExt == 's') call->addRetAttr(Attribute::SExt);
        if (CB->doesNotReturn()) call->setDoesNotReturn();
        if (site.ret->isVoidTy()) return call;
        if (CB->use_empty()) return PoisonValue::get(site.ret);
        if (want.ret->isVoidTy()) return problem("result of a void function is used");
        if (want.ret->isFloatingPointTy() != site.ret->isFloatingPointTy())
            return problem("result read from the other register class");
        Value* r = convertSlot(B, call, site.ret, want.retExt, error);
        return r ? r : problem(error);
    }

    // GCC-style inline asm the decomp uses in its non-MWCC fallbacks. Each
    // idiom is lowered to its exact meaning; anything else fails.
    Value* inlineAsm(CallBase* CB, IRBuilder<>& B)
    {
        auto* asmValue = cast<InlineAsm>(CB->getCalledOperand());
        StringRef text = StringRef(asmValue->getAsmString()).trim();
        if (text == "frsqrte $0, $1" && CB->arg_size() == 1 && CB->getType()->isFloatingPointTy()) {
            // Reciprocal square root estimate; callers refine it with Newton
            // steps, so the exact value is a valid estimate.
            Value* x = B.CreateFPCast(value(CB->getArgOperand(0), B), CB->getType());
            Value* root = B.CreateUnaryIntrinsic(Intrinsic::sqrt, x);
            return B.CreateFDiv(ConstantFP::get(CB->getType(), 1.0), root);
        }
        fail("inline asm \"" + text + "\" in " + CurGuest->getName());
    }

    uint32_t byvalOffset(CallBase* CB, unsigned arg)
    {
        uint32_t offset = 0;
        for (unsigned i = 0; i < arg; i++)
            if (Type* T = CB->getParamByValType(i)) offset = alignTo(offset + uint32_t(DL.getTypeAllocSize(T)), 8);
        return offset;
    }

    uint32_t callFrameBytes(CallBase* CB)
    {
        uint32_t bytes = 0;
        if (CB->getFunctionType()->isVarArg()) varargLayout(CB, bytes);
        bytes = alignTo(bytes, 8);
        uint32_t byval = 0;
        for (unsigned i = 0; i < CB->arg_size(); i++)
            if (Type* T = CB->getParamByValType(i)) byval = alignTo(byval + uint32_t(DL.getTypeAllocSize(T)), 8);
        return bytes + byval;
    }

    Value* intrinsic(CallInst* CI, Function* F, IRBuilder<>& B)
    {
        switch (F->getIntrinsicID()) {
        case Intrinsic::memcpy:
        case Intrinsic::memmove: {
            Value* dst = hostAddress(B, value(CI->getArgOperand(0), B));
            Value* src = hostAddress(B, value(CI->getArgOperand(1), B));
            Value* len = B.CreateZExtOrTrunc(value(CI->getArgOperand(2), B), I64);
            bool isVolatile = cast<MemIntrinsic>(CI)->isVolatile();
            if (F->getIntrinsicID() == Intrinsic::memcpy)
                return B.CreateMemCpy(dst, MaybeAlign(1), src, MaybeAlign(1), len, isVolatile);
            return B.CreateMemMove(dst, MaybeAlign(1), src, MaybeAlign(1), len, isVolatile);
        }
        case Intrinsic::memset: {
            Value* dst = hostAddress(B, value(CI->getArgOperand(0), B));
            Value* len = B.CreateZExtOrTrunc(value(CI->getArgOperand(2), B), I64);
            return B.CreateMemSet(dst, value(CI->getArgOperand(1), B), len, MaybeAlign(1),
                                  cast<MemIntrinsic>(CI)->isVolatile());
        }
        case Intrinsic::ptrmask:
            return B.CreateAnd(value(CI->getArgOperand(0), B),
                               B.CreateZExtOrTrunc(value(CI->getArgOperand(1), B), I32));
        case Intrinsic::lifetime_start:
        case Intrinsic::lifetime_end:
        case Intrinsic::assume:
        case Intrinsic::experimental_noalias_scope_decl:
        case Intrinsic::dbg_declare:
        case Intrinsic::dbg_value:
        case Intrinsic::dbg_label:
        case Intrinsic::vaend:
        case Intrinsic::invariant_start:
        case Intrinsic::invariant_end:
            return nullptr;
        case Intrinsic::vastart: {
            // PowerPC va_list: gpr, fpr, reserved, overflow_arg_area, reg_save_area.
            // Both register counts are exhausted, so va_arg reads the overflow area.
            if (!CurGuest->isVarArg()) fail("va_start outside a variadic function");
            Value* list = value(CI->getArgOperand(0), B);
            storeGuest(B, I32, B.getInt32(0x08080000), list, false);
            storeGuest(B, I32, CurHost->getArg(CurHost->arg_size() - 1), B.CreateAdd(list, B.getInt32(4)), false);
            storeGuest(B, I32, B.getInt32(0), B.CreateAdd(list, B.getInt32(8)), false);
            return nullptr;
        }
        case Intrinsic::fmuladd: {
            // "Fuse if fast": baseline x86-64 rounds twice and arm64 would fuse.
            // Split it on arm64 so every host computes the same guest state.
            if (!hostIsAArch64()) break;
            Value* product = B.CreateFMul(value(CI->getArgOperand(0), B), value(CI->getArgOperand(1), B));
            return B.CreateFAdd(product, value(CI->getArgOperand(2), B));
        }
        case Intrinsic::stacksave:
            return B.CreateLoad(I32, threadSP(B));
        case Intrinsic::stackrestore:
            B.CreateStore(value(CI->getArgOperand(0), B), threadSP(B));
            return nullptr;
        case Intrinsic::vacopy: {
            Value* dst = hostAddress(B, value(CI->getArgOperand(0), B));
            Value* src = hostAddress(B, value(CI->getArgOperand(1), B));
            return B.CreateMemCpy(dst, MaybeAlign(1), src, MaybeAlign(1), 12);
        }
        default:
            break;
        }
        FunctionType* FT = F->getFunctionType();
        if (lower(FT->getReturnType()) != FT->getReturnType()) fail("pointer intrinsic " + F->getName());
        for (Type* P : FT->params())
            if (lower(P) != P) fail("pointer intrinsic " + F->getName());
        if (F->getName().starts_with("llvm.ppc.")) fail("PowerPC intrinsic " + F->getName());
        FunctionCallee hostF = H->getOrInsertFunction(F->getName(), FT, F->getAttributes());
        std::vector<Value*> args;
        for (Use& U : CI->args()) args.push_back(value(U.get(), B));
        return B.CreateCall(hostF, args);
    }

    // ---- instructions ------------------------------------------------------

    Value* translate(Instruction* I, IRBuilder<>& B)
    {
        switch (I->getOpcode()) {
        case Instruction::Alloca: {
            auto* A = cast<AllocaInst>(I);
            auto it = FrameSlots.find(A);
            if (it != FrameSlots.end()) return B.CreateAdd(Frame, B.getInt32(it->second));
            // Dynamic alloca (__alloca, VLAs): carve it from the guest stack
            // below the frame; the return path restores the caller's pointer.
            uint32_t align = std::max<uint32_t>(A->getAlign().value(), 16);
            Value* count = B.CreateZExtOrTrunc(value(A->getArraySize(), B), I32);
            Value* bytes = B.CreateMul(count, B.getInt32(uint32_t(DL.getTypeAllocSize(A->getAllocatedType()))));
            Value* sp = threadSP(B);
            Value* top = B.CreateAnd(B.CreateSub(B.CreateLoad(I32, sp), bytes), B.getInt32(~(align - 1)));
            B.CreateStore(top, sp);
            return top;
        }
        case Instruction::Load: {
            auto* L = cast<LoadInst>(I);
            if (L->isAtomic()) fail("atomic load in " + CurGuest->getName());
            return loadGuest(B, L->getType(), value(L->getPointerOperand(), B),
                             L->isVolatile() || hardwareAddress(L->getPointerOperand()));
        }
        case Instruction::Store: {
            auto* S = cast<StoreInst>(I);
            if (S->isAtomic()) fail("atomic store in " + CurGuest->getName());
            storeGuest(B, S->getValueOperand()->getType(), value(S->getValueOperand(), B),
                       value(S->getPointerOperand(), B), S->isVolatile() || hardwareAddress(S->getPointerOperand()));
            return nullptr;
        }
        case Instruction::GetElementPtr:
            return gep(cast<GetElementPtrInst>(I), B);
        case Instruction::Call:
        case Instruction::Invoke:
        case Instruction::CallBr:
            return call(cast<CallBase>(I), B);
        case Instruction::PtrToInt:
            return B.CreateZExtOrTrunc(value(I->getOperand(0), B), I->getType());
        case Instruction::IntToPtr:
            return B.CreateZExtOrTrunc(value(I->getOperand(0), B), I32);
        case Instruction::AddrSpaceCast:
            return value(I->getOperand(0), B);
        case Instruction::BitCast:
            if (I->getType()->isPointerTy()) return value(I->getOperand(0), B);
            break;
        case Instruction::Ret: {
            if (SavedSP) B.CreateStore(SavedSP, threadSP(B));
            auto* R = cast<ReturnInst>(I);
            return R->getReturnValue() ? B.CreateRet(value(R->getReturnValue(), B)) : B.CreateRetVoid();
        }
        case Instruction::PHI: {
            PHINode* P = B.CreatePHI(lower(I->getType()), cast<PHINode>(I)->getNumIncomingValues());
            return P;
        }
        case Instruction::SDiv:
        case Instruction::UDiv:
        case Instruction::SRem:
        case Instruction::URem:
            return division(cast<BinaryOperator>(I), B);
        case Instruction::FPToSI:
        case Instruction::FPToUI:
            if (hostIsAArch64()) return floatToInt(I, B);
            break;
        case Instruction::AtomicRMW:
        case Instruction::AtomicCmpXchg:
        case Instruction::Fence:
            fail("atomics in " + CurGuest->getName());
        case Instruction::VAArg:
        case Instruction::LandingPad:
        case Instruction::Resume:
        case Instruction::CleanupPad:
        case Instruction::CatchPad:
        case Instruction::CatchSwitch:
        case Instruction::CleanupRet:
        case Instruction::CatchRet:
            fail(Twine("unsupported instruction ") + I->getOpcodeName() + " in " + CurGuest->getName());
        default:
            break;
        }
        // Everything else has the same meaning on i32 guest addresses.
        Instruction* N = I->clone();
        N->dropUnknownNonDebugMetadata();
        N->setDebugLoc(DebugLoc());
        for (unsigned i = 0; i < I->getNumOperands(); i++) {
            Value* op = I->getOperand(i);
            if (auto* BB = dyn_cast<BasicBlock>(op))
                N->setOperand(i, BMap.at(BB));
            else
                N->setOperand(i, value(op, B));
        }
        N->mutateType(lower(I->getType()));
        B.Insert(N);
        return N;
    }

    bool hostIsAArch64() const { return Triple(H->getTargetTriple()).isAArch64(); }

    // Float to integer on arm64 hosts. LLVM leaves out-of-range values undefined,
    // and arm64 clamps where PowerPC code wraps: (u8)-1.0f would be 0, not 255.
    // MWCC converts to signed and narrow types with fctiwz (saturating, NaN gives
    // 0x80000000) and keeps the low bits; u32 is its __cvt_fp2unsigned routine
    // (negative gives 0, too large or NaN gives 0xFFFFFFFF). x86-64 hosts already
    // agree with fctiwz except above INT32_MAX and keep their conversion.
    Value* floatToInt(Instruction* I, IRBuilder<>& B)
    {
        Value* x = value(I->getOperand(0), B);
        Type* T = I->getType();
        if (!T->isIntegerTy()) fail("vector float conversion in " + CurGuest->getName());
        const unsigned bits = T->getIntegerBitWidth();
        const bool toUnsigned32 = I->getOpcode() == Instruction::FPToUI && bits == 32;
        if (bits > 32) return B.CreateCast(cast<CastInst>(I)->getOpcode(), x, T);
        Value* converted = B.CreateIntrinsic(toUnsigned32 ? Intrinsic::fptoui_sat : Intrinsic::fptosi_sat,
                                             {I32, x->getType()}, {x});
        Value* nan = B.getInt32(toUnsigned32 ? 0xFFFFFFFFu : 0x80000000u);
        converted = B.CreateSelect(B.CreateFCmpUNO(x, x), nan, converted);
        return bits < 32 ? B.CreateTrunc(converted, T) : converted;
    }

    // Integer division never traps on PowerPC, but host division does. divwu by
    // zero gives 0; divw by zero or 0x80000000 / -1 gives -1 for a negative
    // dividend and 0 otherwise (Dolphin's hardware-tested interpreter). PowerPC
    // has no remainder instruction: compilers emit a - (a / b) * b, so the
    // remainder follows from that quotient. Narrower types are divided as
    // extended 32-bit values, as PowerPC code does. 64-bit division is MWCC's
    // __div2i/__div2u routine, whose result for these cases is not modelled:
    // the runtime stops by name there instead (xd_guest_div64_check).
    Value* division(BinaryOperator* I, IRBuilder<>& B)
    {
        const auto op = I->getOpcode();
        const bool sign = op == Instruction::SDiv || op == Instruction::SRem;
        const bool rem = op == Instruction::SRem || op == Instruction::URem;
        Type* T = I->getType();
        if (!T->isIntegerTy()) fail("vector integer division in " + CurGuest->getName());
        const unsigned bits = T->getIntegerBitWidth();
        Value* a = value(I->getOperand(0), B);
        Value* b = value(I->getOperand(1), B);
        if (auto* C = dyn_cast<ConstantInt>(I->getOperand(1)); C && !C->isZero() && !(sign && C->isMinusOne()))
            return B.CreateBinOp(op, a, b);  // cannot trap
        if (bits > 32) {
            if (bits != 64) fail("integer division wider than 64 bits in " + CurGuest->getName());
            FunctionCallee check = H->getOrInsertFunction("xd_guest_div64_check",
                                                          FunctionType::get(Void, {I64, I64, I32}, false));
            B.CreateCall(check, {a, b, B.getInt32(sign ? 1 : 0)});
            return B.CreateBinOp(op, a, b);
        }
        if (bits < 32) {
            a = sign ? B.CreateSExt(a, I32) : B.CreateZExt(a, I32);
            b = sign ? B.CreateSExt(b, I32) : B.CreateZExt(b, I32);
        }
        Value* zero = B.CreateICmpEQ(b, B.getInt32(0));
        Value* bad = zero;
        if (sign)
            bad = B.CreateOr(zero, B.CreateAnd(B.CreateICmpEQ(a, B.getInt32(0x80000000u)),
                                               B.CreateICmpEQ(b, B.getInt32(0xFFFFFFFFu))));
        Value* safe = B.CreateSelect(bad, B.getInt32(1), b);
        Value* q = sign ? B.CreateSDiv(a, safe) : B.CreateUDiv(a, safe);
        Value* undefinedQ = sign ? B.CreateSelect(B.CreateICmpSLT(a, B.getInt32(0)), B.getInt32(0xFFFFFFFFu), B.getInt32(0))
                                 : B.getInt32(0);
        q = B.CreateSelect(bad, undefinedQ, q);
        Value* result = rem ? B.CreateSub(a, B.CreateMul(q, b)) : q;
        return bits < 32 ? B.CreateTrunc(result, T) : result;
    }

    Value* threadSP(IRBuilder<>& B)
    {
        return B.CreateThreadLocalAddress(GuestSP);
    }

    void lowerFunction(Function& F)
    {
        CurGuest = &F;
        CurHost = Functions.at(&F);
        VMap.clear();
        BMap.clear();
        FrameSlots.clear();
        CallSlots.clear();
        Frame = SavedSP = nullptr;

        // Guest stack frame: static allocas, byval copies and variadic areas.
        uint32_t frame = 0;
        bool dynamicStack = false;
        for (BasicBlock& BB : F)
            for (Instruction& I : BB) {
                if (auto* A = dyn_cast<AllocaInst>(&I)) {
                    if (!A->isStaticAlloca()) {
                        dynamicStack = true;
                        continue;
                    }
                    uint32_t align = std::max<uint32_t>(A->getAlign().value(), 4);
                    frame = alignTo(frame, align);
                    FrameSlots[A] = frame;
                    frame += uint32_t(*A->getAllocationSize(DL));
                } else if (auto* CB = dyn_cast<CallBase>(&I)) {
                    uint32_t bytes = callFrameBytes(CB);
                    if (bytes) {
                        frame = alignTo(frame, 8);
                        CallSlots[CB] = frame;
                        frame += bytes;
                    }
                }
            }
        frame = alignTo(frame, 16);

        for (BasicBlock& BB : F) BMap[&BB] = BasicBlock::Create(C, BB.getName(), CurHost);
        for (unsigned i = 0; i < F.arg_size(); i++) VMap[F.getArg(i)] = CurHost->getArg(i);

        BasicBlock* entry = BMap.at(&F.getEntryBlock());
        IRBuilder<> prologue(entry);
        if (frame || dynamicStack) {
            Value* sp = threadSP(prologue);
            SavedSP = prologue.CreateLoad(I32, sp);
            Frame = prologue.CreateAnd(prologue.CreateSub(SavedSP, prologue.getInt32(frame)), prologue.getInt32(~15u));
            prologue.CreateStore(Frame, sp);
        }

        std::vector<std::pair<PHINode*, PHINode*>> phis;
        ReversePostOrderTraversal<Function*> rpo(&F);
        std::set<BasicBlock*> reached;
        for (BasicBlock* BB : rpo) reached.insert(BB);
        for (BasicBlock* BB : rpo) {
            IRBuilder<> B(BMap.at(BB));
            for (Instruction& I : *BB) {
                Value* result = translate(&I, B);
                if (auto* P = dyn_cast<PHINode>(&I)) phis.push_back({P, cast<PHINode>(result)});
                if (result && !I.getType()->isVoidTy()) VMap[&I] = result;
            }
        }
        for (auto& [old, phi] : phis)
            for (unsigned i = 0; i < old->getNumIncomingValues(); i++) {
                BasicBlock* from = old->getIncomingBlock(i);
                if (!reached.count(from)) continue;
                BasicBlock* hostFrom = BMap.at(from);
                IRBuilder<> B(hostFrom->getTerminator());
                phi->addIncoming(value(old->getIncomingValue(i), B), hostFrom);
            }
        for (BasicBlock& BB : F)
            if (!reached.count(&BB)) BMap.at(&BB)->eraseFromParent();
        CurGuest = nullptr;
        CurHost = nullptr;
    }

    // ---- static data -------------------------------------------------------

    void putBE(std::vector<uint8_t>& bytes, uint64_t offset, const APInt& v, unsigned size)
    {
        for (unsigned i = 0; i < size; i++)
            bytes[offset + i] = uint8_t(v.lshr(8 * (size - 1 - i)).getZExtValue() & 0xff);
    }

    void serialize(Constant* K, uint64_t offset, std::vector<uint8_t>& bytes, std::vector<Reloc>& relocs)
    {
        Type* T = K->getType();
        if (isa<ConstantAggregateZero>(K) || isa<ConstantPointerNull>(K) || isa<UndefValue>(K)) return;
        if (auto* CI = dyn_cast<ConstantInt>(K)) {
            putBE(bytes, offset, CI->getValue().zextOrTrunc(std::max(8u, CI->getBitWidth())),
                  unsigned(DL.getTypeStoreSize(T)));
            return;
        }
        if (auto* CF = dyn_cast<ConstantFP>(K)) {
            putBE(bytes, offset, CF->getValueAPF().bitcastToAPInt(), unsigned(DL.getTypeStoreSize(T)));
            return;
        }
        if (auto* D = dyn_cast<ConstantDataSequential>(K)) {
            uint64_t stride = DL.getTypeAllocSize(D->getElementType());
            for (unsigned i = 0; i < D->getNumElements(); i++)
                serialize(D->getElementAsConstant(i), offset + i * stride, bytes, relocs);
            return;
        }
        if (auto* S = dyn_cast<ConstantStruct>(K)) {
            const StructLayout* SL = DL.getStructLayout(S->getType());
            for (unsigned i = 0; i < S->getNumOperands(); i++)
                serialize(S->getOperand(i), offset + SL->getElementOffset(i), bytes, relocs);
            return;
        }
        if (isa<ConstantArray>(K) || isa<ConstantVector>(K)) {
            Type* E = isa<ConstantArray>(K) ? cast<ArrayType>(T)->getElementType() : cast<VectorType>(T)->getElementType();
            uint64_t stride = DL.getTypeAllocSize(E);
            for (unsigned i = 0; i < K->getNumOperands(); i++)
                serialize(cast<Constant>(K->getOperand(i)), offset + i * stride, bytes, relocs);
            return;
        }
        if (isa<GlobalValue>(K) || isa<ConstantExpr>(K)) {
            if (DL.getTypeStoreSize(T) != 4) fail("relocation that is not 32 bits wide");
            relocs.push_back({offset, K});
            return;
        }
        fail("unsupported static initializer");
    }

    void emitInit()
    {
        FunctionType* initType = FunctionType::get(Void, false);
        Function* phase1 = Function::Create(initType, GlobalValue::InternalLinkage, "__xd_init1." + ModuleId, H.get());
        Function* phase2 = Function::Create(initType, GlobalValue::InternalLinkage, "__xd_init2." + ModuleId, H.get());
        IRBuilder<> B1(BasicBlock::Create(C, "", phase1));
        IRBuilder<> B2(BasicBlock::Create(C, "", phase2));

        // Phase 1: give every defined global a guest address. A merged
        // (linkonce/weak) holder keeps the first address it received.
        for (auto& [V, holder] : HolderOrder) {
            if (V->isDeclaration()) continue;
            uint64_t size = std::max<uint64_t>(DL.getTypeAllocSize(V->getValueType()), 1);
            uint32_t align = std::max<uint32_t>(V->getAlign() ? V->getAlign()->value() : 4, 4);
            // The game hands static buffers to DMA engines (DVD, ARAM, GX) that
            // require 32-byte alignment, which retail got from MWCC's object
            // placement rather than from the source. Every such buffer is at
            // least 32 bytes, so give all objects that large 32-byte alignment.
            if (size >= 32) align = std::max<uint32_t>(align, 32);
            Value* current = B1.CreateLoad(I32, holder);
            BasicBlock* assign = BasicBlock::Create(C, "", phase1);
            BasicBlock* next = BasicBlock::Create(C, "", phase1);
            B1.CreateCondBr(B1.CreateICmpEQ(current, B1.getInt32(0)), assign, next);
            B1.SetInsertPoint(assign);
            B1.CreateStore(B1.CreateCall(StaticAlloc, {B1.getInt32(uint32_t(size)), B1.getInt32(align)}), holder);
            B1.CreateBr(next);
            B1.SetInsertPoint(next);
        }

        // Phase 2: initial contents, then relocations.
        for (auto& [V, holder] : HolderOrder) {
            if (V->isDeclaration() || !V->hasInitializer()) continue;
            Constant* init = V->getInitializer();
            if (isa<ConstantAggregateZero>(init) || isa<UndefValue>(init)) continue;
            uint64_t size = DL.getTypeAllocSize(V->getValueType());
            std::vector<uint8_t> bytes(size, 0);
            std::vector<Reloc> relocs;
            serialize(init, 0, bytes, relocs);
            Value* address = B2.CreateLoad(I32, holder);
            bool zero = std::all_of(bytes.begin(), bytes.end(), [](uint8_t b) { return b == 0; });
            if (!zero) {
                Constant* data = ConstantDataArray::get(C, ArrayRef<uint8_t>(bytes));
                auto* blob = new GlobalVariable(*H, data->getType(), true, GlobalValue::PrivateLinkage, data,
                                                "__xd_image." + V->getName());
                B2.CreateMemCpy(hostAddress(B2, address), MaybeAlign(1), blob, MaybeAlign(1), size);
            }
            for (Reloc& R : relocs) {
                Value* target = constant(R.target, B2);
                if (target->getType() != I32) target = B2.CreateZExtOrTrunc(target, I32);
                storeGuest(B2, I32, target, B2.CreateAdd(address, B2.getInt32(uint32_t(R.offset))), false);
            }
        }
        // Static constructors after this module's data is in place.
        for (auto& [priority, F] : Ctors)
            B2.CreateCall(RegisterCtor, {B2.getInt32(priority), Functions.at(F)});
        B2.CreateRetVoid();

        // Token holders, including those created for relocations above.
        for (auto& [F, holder] : TokenOrder) B1.CreateStore(B1.CreateCall(FnToken, {Functions.at(F)}), holder);
        B1.CreateRetVoid();

        Function* ctor = Function::Create(initType, GlobalValue::InternalLinkage, "__xd_register." + ModuleId, H.get());
        IRBuilder<> B(BasicBlock::Create(C, "", ctor));
        B.CreateCall(RegisterModule, {phase1, phase2});
        B.CreateRetVoid();
        appendToGlobalCtors(ctor);
    }

    void appendToGlobalCtors(Function* F)
    {
        StructType* entry = StructType::get(I32, Ptr, Ptr);
        Constant* value = ConstantStruct::get(entry, {ConstantInt::get(I32, 65535), F, ConstantPointerNull::get(cast<PointerType>(Ptr))});
        ArrayType* type = ArrayType::get(entry, 1);
        new GlobalVariable(*H, type, false, GlobalValue::AppendingLinkage, ConstantArray::get(type, {value}),
                           "llvm.global_ctors");
    }
};

} // namespace

// MWCC never removes or merges accesses to constant hardware addresses, and
// the decomp writes the GX FIFO (0xCC008000) through plain pointers. Before
// Clang's optimizer can treat repeated stores there as dead, promote locals
// (so pointers held in variables become constants) and mark every load and
// store to a constant address in 0xCC000000-0xCCFFFFFF volatile.
static bool constantHardwareAddress(const DataLayout& DL, Value* pointer)
{
    APInt offset(DL.getIndexTypeSizeInBits(pointer->getType()), 0);
    Value* base = pointer->stripAndAccumulateConstantOffsets(DL, offset, true);
    auto* E = dyn_cast<ConstantExpr>(base);
    if (!E || E->getOpcode() != Instruction::IntToPtr) return false;
    auto* address = dyn_cast<ConstantInt>(E->getOperand(0));
    if (!address) return false;
    uint64_t a = (address->getZExtValue() + offset.getSExtValue()) & 0xffffffffu;
    return a >= 0xCC000000u && a < 0xCD000000u;
}

// Whether a load from a promotable local can run before any store to it:
// some path from the entry block reaches it without passing a store. (Clang
// returns through a `retval` local; a path that falls off the end of the
// function never stores it.)
static bool mayReadUninitialized(LoadInst* L)
{
    auto* A = dyn_cast<AllocaInst>(L->getPointerOperand()->stripPointerCasts());
    if (!A || !isAllocaPromotable(A)) return false;
    auto stores = [A](BasicBlock* B, Instruction* stop) {
        for (Instruction& I : *B) {
            if (&I == stop) break;
            if (auto* S = dyn_cast<StoreInst>(&I))
                if (S->getPointerOperand()->stripPointerCasts() == A) return true;
        }
        return false;
    };
    BasicBlock* start = L->getParent();
    if (stores(start, L)) return false;
    BasicBlock* entry = &L->getFunction()->getEntryBlock();
    if (start == entry) return true;
    SmallPtrSet<BasicBlock*, 32> seen;
    std::vector<BasicBlock*> work(pred_begin(start), pred_end(start));
    while (!work.empty()) {
        BasicBlock* B = work.back();
        work.pop_back();
        if (!seen.insert(B).second || stores(B, nullptr)) continue;
        if (B == entry) return true;
        work.insert(work.end(), pred_begin(B), pred_end(B));
    }
    return false;
}

// A sentinel value reaches a return through phis and selects.
static bool returnsSentinel(Value* V, SmallPtrSetImpl<Value*>& seen)
{
    if (auto* C = dyn_cast<CallInst>(V))
        if (Function* F = C->getCalledFunction())
            return F->getName().starts_with("xd.undefined.return.");
    if (!seen.insert(V).second) return false;
    if (auto* P = dyn_cast<PHINode>(V)) {
        for (Value* in : P->incoming_values())
            if (returnsSentinel(in, seen)) return true;
    } else if (auto* S = dyn_cast<SelectInst>(V)) {
        return returnsSentinel(S->getTrueValue(), seen) || returnsSentinel(S->getFalseValue(), seen);
    }
    return false;
}

// A non-void function that can end without a return value: MWCC returns
// whatever r3 holds (often the last call's result); Clang leaves it undefined.
// On a copy of the unit, Clang's uninitialized return slot (`retval`) starts
// with a sentinel call; promotion and a cleanup pipeline that does not
// speculate remove infeasible paths (Clang's cleanup switches), and any
// sentinel still reaching a return names the function. Only the return slot
// counts: an uninitialized ordinary local on an impossible path (an invalid
// enum after a retail OSPanic, which returns) is undefined on retail as well.
static void checkMissingReturns(Module& M)
{
    std::unique_ptr<Module> copy = CloneModule(M);
    bool any = false;
    for (Function& F : *copy) {
        if (F.isDeclaration()) continue;
        for (BasicBlock& BB : F)
            if (auto* R = dyn_cast<ReturnInst>(BB.getTerminator()))
                if (Value* V = R->getReturnValue()) {
                    if (isa<UndefValue>(V))
                        fail("function " + F.getName() + " can return an undefined value (missing return)");
                    auto* L = dyn_cast<LoadInst>(V);
                    if (!L || !mayReadUninitialized(L)) continue;
                    auto* A = cast<AllocaInst>(L->getPointerOperand()->stripPointerCasts());
                    if (A->getName() != "retval") continue;
                    Type* T = L->getType();
                    std::string name = "xd.undefined.return.";
                    raw_string_ostream os(name);
                    T->print(os);
                    FunctionCallee sentinel = copy->getOrInsertFunction(os.str(), FunctionType::get(T, false));
                    if (auto* S = dyn_cast<Function>(sentinel.getCallee())) {
                        S->setDoesNotAccessMemory();
                        S->setDoesNotThrow();
                        S->setWillReturn();
                    }
                    IRBuilder<> b(A->getNextNode());
                    b.CreateStore(b.CreateCall(sentinel), A);
                    any = true;
                }
    }
    if (!any) return;
    LoopAnalysisManager LAM;
    FunctionAnalysisManager FAM;
    CGSCCAnalysisManager CGAM;
    ModuleAnalysisManager MAM;
    PassBuilder PB;
    PB.registerModuleAnalyses(MAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);
    ModulePassManager MPM;
    if (auto error = PB.parsePassPipeline(
            MPM, "function(sroa,early-cse,sccp,jump-threading,simplifycfg<no-speculate-blocks>,adce,"
                 "jump-threading,simplifycfg<no-speculate-blocks>)"))
        fail("missing-return pipeline: " + toString(std::move(error)));
    MPM.run(*copy, MAM);
    if (const char* dump = std::getenv("XDLOWER_MISSING_RETURN_DUMP")) {
        std::error_code ec;
        raw_fd_ostream out(dump, ec);
        if (!ec) copy->print(out, nullptr);
    }
    for (Function& F : *copy)
        for (BasicBlock& BB : F)
            if (auto* R = dyn_cast<ReturnInst>(BB.getTerminator()))
                if (Value* V = R->getReturnValue()) {
                    SmallPtrSet<Value*, 16> seen;
                    if (returnsSentinel(V, seen))
                        fail("function " + F.getName() + " can return an undefined value (missing return)");
                }
}

static void prepareGuest(Module& M)
{
    checkMissingReturns(M);
    const DataLayout& DL = M.getDataLayout();
    for (Function& F : M) {
        if (F.isDeclaration()) continue;
        std::vector<AllocaInst*> promotable;
        for (Instruction& I : F.getEntryBlock())
            if (auto* A = dyn_cast<AllocaInst>(&I))
                if (isAllocaPromotable(A)) promotable.push_back(A);
        if (!promotable.empty()) {
            DominatorTree DT(F);
            PromoteMemToReg(promotable, DT);
        }
        for (BasicBlock& BB : F)
            for (Instruction& I : BB) {
                if (auto* L = dyn_cast<LoadInst>(&I)) {
                    if (constantHardwareAddress(DL, L->getPointerOperand())) L->setVolatile(true);
                } else if (auto* S = dyn_cast<StoreInst>(&I)) {
                    if (constantHardwareAddress(DL, S->getPointerOperand())) S->setVolatile(true);
                } else if (auto* MI = dyn_cast<MemIntrinsic>(&I)) {
                    bool hw = constantHardwareAddress(DL, MI->getDest());
                    if (auto* T = dyn_cast<MemTransferInst>(MI)) hw = hw || constantHardwareAddress(DL, T->getSource());
                    if (hw) fail("memory intrinsic on a hardware register in " + F.getName());
                }
            }
    }
}

// ---- hook manifest (-hooks) ------------------------------------------------
//
// port/hooks.txt, one rule per line after the header "xd-hooks 1":
//
//   wrap      [UNIT::]FUNCTION              ALIAS
//   redirect  [UNIT::]CALLER -> CALLEE      ALIAS
//   export    UNIT::VARIABLE                ALIAS
//
// Names are the exact guest IR names (Clang's, so C++ statics are Itanium
// mangled). UNIT is a decomp unit path (game/pxdvs/app/fight/fightMain.cpp);
// a rule with a unit names a static of that unit, one without names an
// external symbol. Host names (scripts/port_guest.py generates them as
// XDH_<alias> macros):
//
//   wrap F (external)   every use of F, calls and address-taken uses alike,
//                       reaches the host's xdg_F; the definition becomes
//                       xdg_F$xd_orig.
//   wrap U::F (static)  uses reach xdg_xd_hook$ALIAS; the definition becomes
//                       the external xdg_xd_orig$ALIAS.
//   redirect C -> F     direct calls of F written in C call xdg_xd_hook$ALIAS
//                       (F's type) instead; done before -O2, so the redirect
//                       stays with those calls when C is inlined elsewhere.
//   export U::V         the static V becomes the external xdg_xd_data$ALIAS.
//
// Every rule that names this unit and cannot be applied exactly fails by name.
// Whether each unqualified rule matched exactly one unit is checked over the
// whole build from the -hooks-report files.
namespace {

struct HookRule {
    unsigned line;
    std::string text, kind, unit, symbol, callee, alias;
};

std::string moduleIdOf(StringRef unit)
{
    std::string id = unit.str();
    for (char& c : id)
        if (!isalnum(static_cast<unsigned char>(c)) && c != '_') c = '_';
    return id;
}

std::vector<HookRule> parseHooks(const std::string& path)
{
    auto buffer = MemoryBuffer::getFile(path);
    if (!buffer) fail("cannot read hook manifest " + path);
    SmallVector<StringRef, 0> lines;
    (*buffer)->getBuffer().split(lines, '\n', -1, true);
    std::vector<HookRule> rules;
    std::set<std::string> aliases, targets;
    bool header = false;
    for (unsigned n = 0; n < lines.size(); n++) {
        std::string text = lines[n].split('#').first.trim().str();
        std::replace(text.begin(), text.end(), '\t', ' ');
        StringRef line = StringRef(text).trim();
        if (line.empty()) continue;
        SmallVector<StringRef, 6> words;
        line.split(words, ' ', -1, false);
        std::string where = path + ":" + std::to_string(n + 1) + ": ";
        if (!header) {
            if (words.size() != 2 || words[0] != "xd-hooks" || words[1] != "1")
                fail(where + "a hook manifest starts with the line 'xd-hooks 1'");
            header = true;
            continue;
        }
        HookRule R;
        R.line = n + 1;
        R.text = line.str();
        R.kind = words[0].str();
        StringRef target;
        if (R.kind == "wrap" || R.kind == "export") {
            if (words.size() != 3) fail(where + "expected '" + R.kind + " SYMBOL ALIAS': " + line.str());
            target = words[1];
            R.alias = words[2].str();
        } else if (R.kind == "redirect") {
            if (words.size() != 5 || words[2] != "->")
                fail(where + "expected 'redirect CALLER -> CALLEE ALIAS': " + line.str());
            target = words[1];
            R.callee = words[3].str();
            R.alias = words[4].str();
        } else {
            fail(where + "unknown rule kind '" + R.kind + "' (wrap, redirect or export): " + line.str());
        }
        auto [unit, symbol] = target.split("::");
        if (symbol.empty()) {
            symbol = unit;
            unit = "";
        }
        R.unit = unit.str();
        R.symbol = symbol.str();
        if (R.symbol.empty() || R.symbol.find_first_of("$:") != std::string::npos)
            fail(where + "bad symbol name in: " + line.str());
        if (R.alias.empty() || isdigit(static_cast<unsigned char>(R.alias[0])) ||
            !std::all_of(R.alias.begin(), R.alias.end(),
                         [](char c) { return isalnum(static_cast<unsigned char>(c)) || c == '_'; }))
            fail(where + "alias '" + R.alias + "' is not a C identifier: " + line.str());
        if (!aliases.insert(R.alias).second) fail(where + "alias '" + R.alias + "' is used twice: " + line.str());
        if (R.kind == "export" && R.unit.empty())
            fail(where + "export names a static as UNIT::NAME (an external variable is already xdg_" + R.symbol +
                 "): " + line.str());
        std::string key = R.kind + " " + R.unit + "::" + R.symbol + (R.kind == "redirect" ? " " + R.callee : "");
        if (R.kind != "redirect") key = "def " + R.unit + "::" + R.symbol;
        if (!targets.insert(key).second) fail(where + "a second rule for the same symbol: " + line.str());
        rules.push_back(std::move(R));
    }
    if (!header) fail(path + ": a hook manifest starts with the line 'xd-hooks 1'");
    return rules;
}

[[noreturn]] void hookFail(const HookRule& R, const Twine& why)
{
    fail("hook rule at line " + Twine(R.line) + " '" + R.text + "' in unit " + std::string(ModuleId) + ": " + why);
}

Function* newHookDeclaration(Module& M, const HookRule& R, Function* like, const std::string& name)
{
    if (M.getNamedValue(name)) hookFail(R, "the name " + name + " is already taken");
    Function* hook = Function::Create(like->getFunctionType(), GlobalValue::ExternalLinkage, name, M);
    AttributeList A = like->getAttributes();
    std::vector<AttributeSet> params;
    for (unsigned i = 0; i < like->arg_size(); i++) params.push_back(A.getParamAttrs(i));
    AttributeSet fn;
    if (like->doesNotReturn()) fn = fn.addAttribute(M.getContext(), Attribute::NoReturn);
    hook->setAttributes(AttributeList::get(M.getContext(), fn, A.getRetAttrs(), params));
    hook->setCallingConv(like->getCallingConv());
    return hook;
}

// RAUW also rewrote llvm.used/llvm.compiler.used; they keep the definition.
void keepUsed(Module& M, Function* hook, Function* original)
{
    for (const char* list : {"llvm.used", "llvm.compiler.used"}) {
        GlobalVariable* V = M.getGlobalVariable(list);
        if (!V || !V->hasInitializer()) continue;
        auto* A = dyn_cast<ConstantArray>(V->getInitializer());
        if (!A) continue;
        std::vector<Constant*> elements;
        bool changed = false;
        for (Use& U : A->operands()) {
            auto* K = cast<Constant>(U.get());
            if (K->stripPointerCasts() == hook) {
                K = original;
                changed = true;
            }
            elements.push_back(K);
        }
        if (changed) V->setInitializer(ConstantArray::get(A->getType(), elements));
    }
}

void checkWrappable(const HookRule& R, Function* F)
{
    if (F->isVarArg()) hookFail(R, F->getName() + " is variadic");
    for (User* U : F->users())
        if (isa<GlobalAlias>(U)) hookFail(R, F->getName() + " has a global alias (" + U->getName() + ")");
    if (F->hasPersonalityFn()) hookFail(R, F->getName() + " has an exception personality");
}

// Returns the report line for one rule: "applied", "local-only" (an
// unqualified rule names a static here) or "" when the rule names another unit.
std::string applyHook(Module& M, const HookRule& R)
{
    bool qualified = !R.unit.empty();
    if (qualified && moduleIdOf(R.unit) != std::string(ModuleId)) return "";
    if (R.kind == "export") {
        GlobalVariable* V = M.getGlobalVariable(R.symbol, true);
        if (!V || V->isDeclaration())
            hookFail(R, "no variable " + R.symbol + " is defined in this unit" +
                            (M.getFunction(R.symbol) ? " (it is a function)" : ""));
        if (!V->hasLocalLinkage()) hookFail(R, R.symbol + " is external; host code reaches it as xdg_" + R.symbol);
        if (V->isThreadLocal()) hookFail(R, R.symbol + " is thread-local");
        V->setName("xd_data$" + R.alias);
        if (V->getName() != "xd_data$" + R.alias) hookFail(R, "the name xd_data$" + R.alias + " is already taken");
        V->setLinkage(GlobalValue::ExternalLinkage);
        V->setVisibility(GlobalValue::DefaultVisibility);
        V->setUnnamedAddr(GlobalValue::UnnamedAddr::None);
        return "applied";
    }
    Function* F = M.getFunction(R.symbol);
    if (!F || F->isDeclaration()) {
        if (qualified)
            hookFail(R, "no function " + R.symbol + " is defined in this unit" +
                            (M.getGlobalVariable(R.symbol, true) ? " (it is a variable)" : ""));
        return "";
    }
    if (!qualified && F->hasLocalLinkage()) return "local-only";
    if (qualified && !F->hasLocalLinkage())
        hookFail(R, R.symbol + " is external; write the rule without a unit");

    if (R.kind == "redirect") {
        Function* callee = M.getFunction(R.callee);
        std::vector<CallBase*> calls;
        if (callee)
            for (BasicBlock& BB : *F)
                for (Instruction& I : BB)
                    if (auto* CB = dyn_cast<CallBase>(&I))
                        if (!CB->isInlineAsm() && CB->getCalledOperand()->stripPointerCasts() == callee)
                            calls.push_back(CB);
        if (calls.empty()) hookFail(R, R.symbol + " has no direct call to " + R.callee);
        if (callee->isVarArg()) hookFail(R, R.callee + " is variadic");
        if (callee->isIntrinsic()) hookFail(R, R.callee + " is an intrinsic");
        for (CallBase* CB : calls) {
            if (isa<InvokeInst>(CB) || isa<CallBrInst>(CB)) hookFail(R, "a call to " + R.callee + " is not a plain call");
            if (CB->getFunctionType() != callee->getFunctionType())
                hookFail(R, R.symbol + " calls " + R.callee + " through a prototype that differs from its own");
        }
        Function* hook = newHookDeclaration(M, R, callee, "xd_hook$" + R.alias);
        for (CallBase* CB : calls) CB->setCalledFunction(hook);
        return "applied";
    }

    // wrap
    checkWrappable(R, F);
    if (!qualified) {
        if (F->getLinkage() != GlobalValue::ExternalLinkage)
            hookFail(R, R.symbol + " is a mergeable (weak, inline or vague-linkage) definition");
        // A C99 external inline definition is mergeable after lowering (functionLinkage).
        if (F->hasFnAttribute(Attribute::InlineHint)) hookFail(R, R.symbol + " is an inline definition");
        std::string name = F->getName().str();
        F->setName(name + "$xd_orig");
        if (F->getName() != name + "$xd_orig") hookFail(R, "the name " + name + "$xd_orig is already taken");
        Function* hook = newHookDeclaration(M, R, F, name);
        F->replaceAllUsesWith(hook);
        keepUsed(M, hook, F);
        return "applied";
    }
    Function* hook = newHookDeclaration(M, R, F, "xd_hook$" + R.alias);
    F->replaceAllUsesWith(hook);
    keepUsed(M, hook, F);
    F->setName("xd_orig$" + R.alias);
    if (F->getName() != "xd_orig$" + R.alias) hookFail(R, "the name xd_orig$" + R.alias + " is already taken");
    F->setLinkage(GlobalValue::ExternalLinkage);
    F->setVisibility(GlobalValue::DefaultVisibility);
    F->setUnnamedAddr(GlobalValue::UnnamedAddr::None);
    return "applied";
}

void applyHooks(Module& M, const std::vector<HookRule>& rules, const std::string& reportPath)
{
    std::string report;
    // Redirects first: they rewrite calls of their callee before a wrap of
    // that callee sends its remaining uses to the wrapper.
    for (const char* kind : {"redirect", "wrap", "export"})
        for (const HookRule& R : rules)
            if (R.kind == kind)
                if (std::string status = applyHook(M, R); !status.empty())
                    report += std::to_string(R.line) + "\t" + status + "\t" + R.text + "\n";
    if (reportPath.empty()) return;
    std::error_code ec;
    raw_fd_ostream out(reportPath, ec);
    if (ec) fail("cannot write " + reportPath + ": " + ec.message());
    out << report;
}

} // namespace

int main(int argc, char** argv)
{
    InitLLVM init(argc, argv);  // UTF-8 arguments on Windows, so any folder name works
    cl::ParseCommandLineOptions(argc, argv, "xdlower: PowerPC guest IR to host IR\n");
    LLVMContext context;
    SMDiagnostic error;
    std::unique_ptr<Module> guest = parseIRFile(InputPath, error, context);
    if (!guest) {
        error.print(argv[0], errs());
        return 1;
    }
    const DataLayout& layout = guest->getDataLayout();
    if (!layout.isBigEndian() || layout.getPointerSize() != 4)
        fail("input must be 32-bit big-endian PowerPC IR");

    if (!HooksPath.empty() && !Prepare) fail("-hooks applies with -prepare (before -O2)");
    if (Prepare) {
        prepareGuest(*guest);
        if (!HooksPath.empty()) {
            applyHooks(*guest, parseHooks(HooksPath), HooksReport);
            if (verifyModule(*guest, &errs())) fail("module failed verification after applying hooks");
        }
        std::error_code ec;
        raw_fd_ostream out(OutputPath, ec);
        if (ec) fail("cannot write " + OutputPath + ": " + ec.message());
        WriteBitcodeToFile(*guest, out);
        return 0;
    }
    Lowerer lowerer(*guest);
    if (ListDefinitions) {
        std::error_code ec;
        raw_fd_ostream out(OutputPath, ec);
        if (ec) fail("cannot write " + OutputPath + ": " + ec.message());
        out << lowerer.definitions();
        return 0;
    }
    if (!SignaturesPath.empty()) lowerer.loadSignatures(SignaturesPath);
    if (!StrongPath.empty()) lowerer.loadStrong(StrongPath);
    std::unique_ptr<Module> host = lowerer.run();
    std::error_code ec;
    raw_fd_ostream out(OutputPath, ec);
    if (ec) fail("cannot write " + OutputPath + ": " + ec.message());
    if (StringRef(OutputPath).ends_with(".bc"))
        WriteBitcodeToFile(*host, out);
    else
        host->print(out, nullptr);
    return 0;
}
