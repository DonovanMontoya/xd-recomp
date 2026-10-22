/* Minimal C library declarations for building the game module without a
   platform SDK. The module resolves these from the host process at load. */
#ifndef XD_TOOLCHAIN_STRING_H
#define XD_TOOLCHAIN_STRING_H
#include <stddef.h>
void* memcpy(void* restrict, const void* restrict, size_t);
void* memmove(void*, const void*, size_t);
void* memset(void*, int, size_t);
int memcmp(const void*, const void*, size_t);
size_t strlen(const char*);
int strcmp(const char*, const char*);
#endif
