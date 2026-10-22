#ifndef XD_TOOLCHAIN_STDIO_H
#define XD_TOOLCHAIN_STDIO_H
#include <stddef.h>
#include <stdarg.h>
typedef struct xd_toolchain_file FILE;
#ifdef __APPLE__
extern FILE* __stderrp;
#define stderr __stderrp
#else
extern FILE* stderr;
#endif
int fprintf(FILE* restrict, const char* restrict, ...);
int printf(const char* restrict, ...);
int snprintf(char* restrict, size_t, const char* restrict, ...);
int fflush(FILE*);
#endif
