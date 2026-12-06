#ifndef ZARQAA_TINYEXPR_MATH_H
#define ZARQAA_TINYEXPR_MATH_H

/* Freestanding double-precision functions for the TinyExpr port. */
#define pow za_legacy_integer_pow
#define fabs za_legacy_fabs
#include "compat/math.h"
#undef pow
#undef fabs

#define ZA_PI 3.14159265358979323846
#define ZA_LN2 0.69314718055994530942

static double sqrt(double x) { return __builtin_sqrt(x); }

static double za_sin_reduced(double x) {
    double z = x * x;
    return x * (1.0 - z / 6.0 + z * z / 120.0 - z * z * z / 5040.0 +
                z * z * z * z / 362880.0 - z * z * z * z * z / 39916800.0 +
                z * z * z * z * z * z / 6227020800.0);
}

static double sin(double x) {
    x -= (double)(long long)(x / (2.0 * ZA_PI)) * (2.0 * ZA_PI);
    if (x > ZA_PI) x -= 2.0 * ZA_PI;
    if (x < -ZA_PI) x += 2.0 * ZA_PI;
    if (x > ZA_PI / 2.0) x = ZA_PI - x;
    if (x < -ZA_PI / 2.0) x = -ZA_PI - x;
    return za_sin_reduced(x);
}

static double cos(double x) { return sin(x + ZA_PI / 2.0); }
static double tan(double x) { double c = cos(x); return c == 0.0 ? NAN : sin(x) / c; }

static double exp(double x) {
    if (x > 709.0) return INFINITY;
    if (x < -745.0) return 0.0;
    int k = (int)(x / ZA_LN2 + (x >= 0 ? 0.5 : -0.5));
    double r = x - k * ZA_LN2, term = 1.0, sum = 1.0;
    for (int n = 1; n < 18; n++) { term *= r / n; sum += term; }
    return ldexp(sum, k);
}

static double log(double x) {
    if (x < 0.0) return NAN;
    if (x == 0.0) return -INFINITY;
    int k = 0;
    while (x >= 2.0) { x *= 0.5; k++; }
    while (x < 1.0) { x *= 2.0; k--; }
    double y = (x - 1.0) / (x + 1.0), y2 = y * y, term = y, sum = 0.0;
    for (int n = 1; n < 40; n += 2) { sum += term / n; term *= y2; }
    return 2.0 * sum + k * ZA_LN2;
}

static double log10(double x) { return log(x) / 2.30258509299404568402; }

static double pow(double base, double exponent) {
    int whole = (int)exponent;
    if ((double)whole == exponent) {
        bool negative = whole < 0; if (negative) whole = -whole;
        double result = 1.0;
        while (whole) { if (whole & 1) result *= base; base *= base; whole >>= 1; }
        return negative ? 1.0 / result : result;
    }
    if (base < 0.0) return NAN;
    return exp(exponent * log(base));
}

static double atan(double x) {
    if (x < 0) return -atan(-x);
    if (x > 1.0) return ZA_PI / 2.0 - atan(1.0 / x);
    if (x > 0.4142135623730950) return ZA_PI / 4.0 + atan((x - 1.0) / (x + 1.0));
    double z = x * x;
    return x * (0.9998660 + z * (-0.3302995 + z * (0.1801410 + z * (-0.0851330 + z * 0.0208351))));
}

static double atan2(double y, double x) {
    if (x > 0) return atan(y / x);
    if (x < 0) return atan(y / x) + (y >= 0 ? ZA_PI : -ZA_PI);
    if (y > 0) return ZA_PI / 2.0;
    if (y < 0) return -ZA_PI / 2.0;
    return 0.0;
}

static double asin(double x) {
    if (x < -1.0 || x > 1.0) return NAN;
    return atan2(x, sqrt(1.0 - x * x));
}
static double acos(double x) { return ZA_PI / 2.0 - asin(x); }
static double sinh(double x) { double e = exp(x); return (e - 1.0 / e) * 0.5; }
static double cosh(double x) { double e = exp(x); return (e + 1.0 / e) * 0.5; }
static double tanh(double x) { double e = exp(2.0 * x); return (e - 1.0) / (e + 1.0); }
static double fmod(double x, double y) { return y == 0.0 ? NAN : x - trunc(x / y) * y; }

#endif
