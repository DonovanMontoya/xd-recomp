// Fiber context switch for the POSIX hosts (Linux and macOS, x86-64 and arm64).
//
// ucontext is not usable everywhere: macOS deprecates it and its arm64 libc does
// not implement makecontext/swapcontext, and on Linux swapcontext makes a
// sigprocmask system call on every switch. This switch saves only the registers
// the platform ABI makes callee-saved, plus the floating-point control state on
// x86-64, on the fiber's own stack.
//
//   xd_ctx_switch(void** save, void* load): pushes the callee-saved state, stores
//   the stack pointer to *save, then loads `load` and pops the state saved there.
//   xd_ctx_init(stack_top, entry, arg): lays out a first frame that "returns" into
//   a trampoline calling entry(arg). entry must not return.
//
// Windows uses native fibers (core.cpp) and does not build this file's code.
#include "fiber_switch.hpp"

#include <stdint.h>

#if XD_CTX_SWITCH

#if defined(__APPLE__)
#define XD_ASM_SYM(name) "_" #name
#else
#define XD_ASM_SYM(name) #name
#endif

#if defined(__x86_64__)

// Frame, from the saved stack pointer up: MXCSR and x87 control word (8 bytes),
// r15, r14, r13, r12, rbx, rbp, return address.
asm(R"(
    .text
    .p2align 4
    .globl )" XD_ASM_SYM(xd_ctx_switch) R"(
)" XD_ASM_SYM(xd_ctx_switch) R"(:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    subq $8, %rsp
    stmxcsr (%rsp)
    fnstcw 4(%rsp)
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    ldmxcsr (%rsp)
    fldcw 4(%rsp)
    addq $8, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret

    .p2align 4
)" XD_ASM_SYM(xd_ctx_trampoline) R"(:
    movq %r12, %rdi
    callq *%r13
    ud2
)");

extern "C" void xd_ctx_trampoline();

void* xd_ctx_init(void* stack_top, void (*entry)(void*), void* arg)
{
    // After the final `ret` the stack pointer is 16-byte aligned, as at a call site.
    auto top = reinterpret_cast<uintptr_t>(stack_top) & ~uintptr_t(15);
    auto* frame = reinterpret_cast<uint64_t*>(top - 64 - 64);
    __builtin_memset(frame, 0, 64);
    const uint32_t mxcsr = 0x1F80;  // default: all exceptions masked, round to nearest
    const uint16_t fcw = 0x037F;    // default x87 control word
    __builtin_memcpy(reinterpret_cast<char*>(frame), &mxcsr, 4);
    __builtin_memcpy(reinterpret_cast<char*>(frame) + 4, &fcw, 2);
    frame[3] = reinterpret_cast<uint64_t>(entry);       // r13
    frame[4] = reinterpret_cast<uint64_t>(arg);         // r12
    frame[7] = reinterpret_cast<uint64_t>(&xd_ctx_trampoline);  // return address
    return frame;
}

#elif defined(__aarch64__)

// Frame (176 bytes): x19-x28, x29 (fp), x30 (lr), d8-d15, 16 bytes of padding.
// x18 is the platform register on Apple and is left alone.
asm(R"(
    .text
    .p2align 2
    .globl )" XD_ASM_SYM(xd_ctx_switch) R"(
)" XD_ASM_SYM(xd_ctx_switch) R"(:
    sub sp, sp, #176
    stp x19, x20, [sp, #0]
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    stp x29, x30, [sp, #80]
    stp d8, d9, [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    mov x9, sp
    str x9, [x0]
    mov sp, x1
    ldp x19, x20, [sp, #0]
    ldp x21, x22, [sp, #16]
    ldp x23, x24, [sp, #32]
    ldp x25, x26, [sp, #48]
    ldp x27, x28, [sp, #64]
    ldp x29, x30, [sp, #80]
    ldp d8, d9, [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    add sp, sp, #176
    ret

    .p2align 2
)" XD_ASM_SYM(xd_ctx_trampoline) R"(:
    mov x0, x20
    blr x19
    brk #0
)");

extern "C" void xd_ctx_trampoline();

void* xd_ctx_init(void* stack_top, void (*entry)(void*), void* arg)
{
    auto top = reinterpret_cast<uintptr_t>(stack_top) & ~uintptr_t(15);
    auto* frame = reinterpret_cast<uint64_t*>(top - 176 - 64);
    __builtin_memset(frame, 0, 176);
    frame[0] = reinterpret_cast<uint64_t>(entry);  // x19
    frame[1] = reinterpret_cast<uint64_t>(arg);    // x20
    frame[10] = 0;                                 // x29: end of the frame chain
    frame[11] = reinterpret_cast<uint64_t>(&xd_ctx_trampoline);  // x30
    return frame;
}

#endif
#endif  // XD_CTX_SWITCH
