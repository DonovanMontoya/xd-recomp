#ifndef XD_TOOLCHAIN_MATH_H
#define XD_TOOLCHAIN_MATH_H
#define NAN __builtin_nanf("")
#define INFINITY __builtin_inff()
#define HUGE_VAL __builtin_huge_val()
#define HUGE_VALF __builtin_huge_valf()
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)
#define isfinite(x) __builtin_isfinite(x)
#define signbit(x) __builtin_signbit(x)
#define fpclassify(x) __builtin_fpclassify(0, 1, 4, 3, 2, x)
double fabs(double);
float fabsf(float);
double fma(double, double, double);
float fmaf(float, float, float);
double sqrt(double);
float sqrtf(float);
double floor(double);
double ceil(double);
double trunc(double);
double round(double);
double rint(double);
double nearbyint(double);
double fmod(double, double);
double copysign(double, double);
double ldexp(double, int);
float ldexpf(float, int);
double frexp(double, int*);
#endif
