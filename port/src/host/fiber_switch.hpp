// Fiber context switch for POSIX hosts; see fiber_switch.cpp.
#pragma once

#if !defined(_WIN32) && (defined(__x86_64__) || defined(__aarch64__))
#define XD_CTX_SWITCH 1
extern "C" void xd_ctx_switch(void** save, void* load);
void* xd_ctx_init(void* stack_top, void (*entry)(void*), void* arg);
#else
#define XD_CTX_SWITCH 0
#endif
