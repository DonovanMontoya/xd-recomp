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
//     functions never collide with the host C library.
//
// Unsupported constructs (inline asm, exceptions, atomics, dynamic allocas)
// are reported and fail the lowering instead of producing wrong code.

#include <llvm/ADT/PostOrderIterator.h>
#include <llvm/Bitcode/BitcodeWriter.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/GetElementPtrTypeIterator.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/InlineAsm.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Operator.h>
#include <llvm/IR/Verifier.h>
#include <llvm/IRReader/IRReader.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/raw_ostream.h>

#include <algorithm>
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

namespace {

constexpr uint32_t kGuestBase = 0x80000000u;
const char* const kPrefix = "xdg_";

[[noreturn]] void fail(const Twine& message)
{
    errs() << "xdlower: " << message << "\n";
    exit(1);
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
        I8 = Type::getInt8Ty(C);
        I32 = Type::getInt32Ty(C);
        I64 = Type::getInt64Ty(C);
        Ptr = PointerType::get(C, 0);
        Void = Type::getVoidTy(C);
        ArenaBase = new GlobalVariable(*H, Ptr, false, GlobalValue::ExternalLinkage, nullptr, "xd_port_arena_base");
        GuestSP = new GlobalVariable(*H, I32, false, GlobalValue::ExternalLinkage, nullptr, "xd_guest_sp", nullptr,
                                     GlobalValue::GeneralDynamicTLSModel);
        FnToken = H->getOrInsertFunction("xd_fn_token", FunctionType::get(I32, {Ptr}, false));
        FnHost = H->getOrInsertFunction("xd_fn_host", FunctionType::get(Ptr, {I32}, false));
        StaticAlloc = H->getOrInsertFunction("xd_guest_static_alloc", FunctionType::get(I32, {I32, I32}, false));
        RegisterModule = H->getOrInsertFunction("xd_guest_register_module", FunctionType::get(Void, {Ptr, Ptr}, false));
        RegisterCtor = H->getOrInsertFunction("xd_guest_register_ctor", FunctionType::get(Void, {I32, Ptr}, false));
    }

    std::unique_ptr<Module> run()
    {
        declareAll();
        for (Function& F : G)
            if (!F.isDeclaration()) lowerFunction(F);
        emitInit();
        if (verifyModule(*H, &errs())) fail("lowered module failed verification");
        return std::move(H);
    }

private:
    Module& G;
    const DataLayout& DL;
    LLVMContext& C;
    std::unique_ptr<Module> H;
    Type *I8, *I32, *I64, *Ptr, *Void;
    GlobalVariable *ArenaBase, *GuestSP;
    FunctionCallee FnToken, FnHost, StaticAlloc, RegisterModule, RegisterCtor;

    std::map<GlobalVariable*, GlobalVariable*> Holders;  // guest global -> i32 address holder
    std::map<Function*, Function*> Functions;            // guest function -> host function
    std::map<Function*, GlobalVariable*> Tokens;         // guest function -> i32 token holder
    std::map<GlobalAlias*, GlobalAlias*> AliasMap;       // guest function alias -> host alias
    std::vector<std::pair<uint32_t, Function*>> Ctors;   // guest static constructors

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

    // ---- declarations ------------------------------------------------------

    void declareAll()
    {
        for (Function& F : G) {
            if (F.isIntrinsic()) continue;
            Function* N = Function::Create(lowerFn(F.getFunctionType()), F.getLinkage(), hostName(F), H.get());
            N->setVisibility(F.getVisibility());
            N->setCallingConv(CallingConv::C);
            if (F.doesNotReturn()) N->setDoesNotReturn();
            N->setDoesNotThrow();
            for (unsigned i = 0; i < F.arg_size(); i++) {
                Type* T = F.getArg(i)->getType();
                if (T->isIntegerTy() && F.hasParamAttribute(i, Attribute::ZExt)) N->addParamAttr(i, Attribute::ZExt);
                if (T->isIntegerTy() && F.hasParamAttribute(i, Attribute::SExt)) N->addParamAttr(i, Attribute::SExt);
            }
            if (F.getReturnType()->isIntegerTy()) {
                if (F.hasRetAttribute(Attribute::ZExt)) N->addRetAttr(Attribute::ZExt);
                if (F.hasRetAttribute(Attribute::SExt)) N->addRetAttr(Attribute::SExt);
            }
            Functions[&F] = N;
        }
        for (GlobalVariable& V : G.globals()) {
            if (V.getName().starts_with("llvm.")) continue;
            if (V.isThreadLocal()) fail("thread-local guest global " + V.getName());
            auto linkage = V.getLinkage();
            Constant* init = V.isDeclaration() ? nullptr : ConstantInt::get(I32, 0);
            auto* holder = new GlobalVariable(*H, I32, false, linkage, init, hostName(V));
            holder->setVisibility(V.getVisibility());
            Holders[&V] = holder;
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
        // Function aliases (Clang's C1/C2 constructor and destructor aliases).
        for (GlobalAlias& A : G.aliases()) {
            auto* target = dyn_cast<Function>(A.getAliasee()->stripPointerCasts());
            if (!target) fail("global alias " + A.getName() + " to data is not supported yet");
            auto* alias = GlobalAlias::create(Functions.at(target)->getFunctionType(),
                                              0, A.getLinkage(), hostName(A), Functions.at(target), H.get());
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

    Value* loadGuest(IRBuilder<>& B, Type* T, Value* guest, bool isVolatile)
    {
        Value* host = hostAddress(B, guest);
        Type* L = lower(T);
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
        Value* host = hostAddress(B, guest);
        Type* L = lower(T);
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
            result = B.CreateCall(HT, target, args);
        } else {
            Value* token = value(CB->getCalledOperand(), B);
            Value* host = B.CreateCall(FnHost, {token});
            result = B.CreateCall(HT, host, args);
        }
        if (CB->doesNotReturn()) result->setDoesNotReturn();
        return result;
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
            if (it == FrameSlots.end()) fail("dynamic alloca in " + CurGuest->getName());
            return B.CreateAdd(Frame, B.getInt32(it->second));
        }
        case Instruction::Load: {
            auto* L = cast<LoadInst>(I);
            if (L->isAtomic()) fail("atomic load in " + CurGuest->getName());
            return loadGuest(B, L->getType(), value(L->getPointerOperand(), B), L->isVolatile());
        }
        case Instruction::Store: {
            auto* S = cast<StoreInst>(I);
            if (S->isAtomic()) fail("atomic store in " + CurGuest->getName());
            storeGuest(B, S->getValueOperand()->getType(), value(S->getValueOperand(), B),
                       value(S->getPointerOperand(), B), S->isVolatile());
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
        for (BasicBlock& BB : F)
            for (Instruction& I : BB) {
                if (auto* A = dyn_cast<AllocaInst>(&I)) {
                    if (!A->isStaticAlloca()) fail("dynamic alloca in " + F.getName());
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
        if (frame) {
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
        for (auto& [V, holder] : Holders) {
            if (V->isDeclaration()) continue;
            uint64_t size = std::max<uint64_t>(DL.getTypeAllocSize(V->getValueType()), 1);
            uint32_t align = std::max<uint32_t>(V->getAlign() ? V->getAlign()->value() : 4, 4);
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
        for (auto& [V, holder] : Holders) {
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
        for (auto& [F, holder] : Tokens) B1.CreateStore(B1.CreateCall(FnToken, {Functions.at(F)}), holder);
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

int main(int argc, char** argv)
{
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

    std::unique_ptr<Module> host = Lowerer(*guest).run();
    std::error_code ec;
    raw_fd_ostream out(OutputPath, ec);
    if (ec) fail("cannot write " + OutputPath + ": " + ec.message());
    if (StringRef(OutputPath).ends_with(".bc"))
        WriteBitcodeToFile(*host, out);
    else
        host->print(out, nullptr);
    return 0;
}
