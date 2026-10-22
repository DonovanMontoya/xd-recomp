#ifndef XD_TOOLCHAIN_STDLIB_H
#define XD_TOOLCHAIN_STDLIB_H
#include <stddef.h>
void* malloc(size_t);
void* calloc(size_t, size_t);
void* realloc(void*, size_t);
void free(void*);
_Noreturn void abort(void);
#endif
