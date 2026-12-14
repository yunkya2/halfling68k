/* Halfling68k FEFUNC ($FExx) package: FLOAT2-equivalent floating
 * point and related functions, split out of dos.c.
 *
 * Register interface: d0-d7 in regs[0..7], a0-a6 in regs[8..14].
 * Result in d0 (and d1 for double), condition codes in frame SR.
 * args points at the caller's stack (for the C-stack forms).
 */
#include "minilibc.h"
#include "console.h"

/* ---- FEFUNC ($FExx): FLOAT2-equivalent floating point package ----
 * Register interface: d0-d7 in regs[0..7], a0-a6 in regs[8..14].
 * Result in d0 (and d1 for double), condition codes in frame SR.
 * Implemented: integer mul/div/mod, rand/srand/randomize,
 * string<->integer conversions, int/float/double conversions and
 * double arithmetic/comparison.  Others return -1 with C set. */
static unsigned short rand_table[55];
static int rand_ptr = -1;
static unsigned long rnd_table[55];
static int rnd_ptr = -1;

static void rand_shuffle(void)
{
    int i;
    for (i = 0; i < 24; i++)
        rand_table[i] -= rand_table[i + 31];
}
static void rand_init(int t)
{
    int i;
    for (i = 0; i < 55; i++) {
        t = (short)t * 15625 + 1;
        rand_table[i] = (unsigned short)t;
    }
    rand_ptr = 54;
    rand_shuffle();
}
static void rnd_shuffle(void)
{
    int i;
    for (i = 0; i < 24; i++)
        rnd_table[i] -= rnd_table[i + 31];
    for (i = 24; i < 55; i++)
        rnd_table[i] -= rnd_table[i - 24];
}
static void rnd_init(int t)
{
    int i;
    for (i = 0; i < 55; i++) {
        t = (short)t * 15625 + 1;
        rnd_table[i] = ((unsigned long)t << 16) | (unsigned short)t;
    }
    rnd_ptr = 54;
    rnd_shuffle();
    rnd_shuffle();
    rnd_shuffle();
}

#define CCR_C 0x01
#define CCR_V 0x02
#define CCR_Z 0x04
#define CCR_N 0x08

static double fe_sin(double x)
{
    double term, sum;
    int i;
    while (x > 3.14159265358979323846) x -= 2 * 3.14159265358979323846;
    while (x < -3.14159265358979323846) x += 2 * 3.14159265358979323846;
    term = x; sum = x;
    for (i = 1; i < 12; i++) {
        term *= -x * x / ((2 * i) * (2 * i + 1));
        sum += term;
    }
    return sum;
}
static double fe_cos(double x)
{
    double term = 1, sum = 1;
    int i;
    while (x > 3.14159265358979323846) x -= 2 * 3.14159265358979323846;
    while (x < -3.14159265358979323846) x += 2 * 3.14159265358979323846;
    for (i = 1; i < 12; i++) {
        term *= -x * x / ((2 * i - 1) * (2 * i));
        sum += term;
    }
    return sum;
}
static double fe_atan(double x)
{
    double term, sum;
    int i, inv = 0;
    if (x > 1) { x = 1 / x; inv = 1; }
    else if (x < -1) { x = 1 / x; inv = -1; }
    term = x; sum = x;
    for (i = 1; i < 40; i++) {
        term *= -x * x;
        sum += term / (2 * i + 1);
    }
    if (inv > 0) sum = 3.14159265358979323846 / 2 - sum;
    else if (inv < 0) sum = -3.14159265358979323846 / 2 - sum;
    return sum;
}
static double fe_log(double x)
{
    double y, term, sum;
    int i, e = 0;
    if (x <= 0) return 0;
    while (x > 1.5) { x /= 2; e++; }
    while (x < 0.75) { x *= 2; e--; }
    y = (x - 1) / (x + 1);
    term = y; sum = y;
    for (i = 1; i < 30; i++) {
        term *= y * y;
        sum += term / (2 * i + 1);
    }
    return 2 * sum + e * 0.69314718055994530942;
}
static double fe_exp(double x)
{
    double term = 1, sum = 1;
    int i, e = 0;
    while (x > 0.5) { x -= 0.69314718055994530942; e++; }
    while (x < -0.5) { x += 0.69314718055994530942; e--; }
    for (i = 1; i < 20; i++) {
        term *= x / i;
        sum += term;
    }
    while (e > 0) { sum *= 2; e--; }
    while (e < 0) { sum /= 2; e++; }
    return sum;
}

/* String <-> double helpers for __VAL/__STOD/__DTOS/__ECVT/__FCVT/__GCVT/__USING */
static const char *fe_parse_double(const char *p, double *out,
                                   int *intflag, long *intval, int *err)
{
    int neg = 0, any = 0, isint = 1, exp10 = 0, eneg = 0;
    double v = 0, scale = 1;
    unsigned long iv = 0;
    int iovf = 0;
    *err = 0; *intflag = 0; *intval = 0;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    for (; *p >= '0' && *p <= '9'; p++) {
        any = 1;
        v = v * 10 + (*p - '0');
        if (iv > (0xFFFFFFFFUL - 9) / 10) iovf = 1;
        iv = iv * 10 + (*p - '0');
    }
    if (*p == '.') {
        isint = 0;
        for (p++; *p >= '0' && *p <= '9'; p++) {
            any = 1;
            scale /= 10;
            v += (*p - '0') * scale;
        }
    }
    if (!any) { *err = 1; *out = 0; return p; }
    if (*p == 'E' || *p == 'e' || *p == 'D' || *p == 'd') {
        const char *q = p + 1;
        int eany = 0;
        if (*q == '+' || *q == '-') { eneg = (*q == '-'); q++; }
        for (; *q >= '0' && *q <= '9'; q++) {
            eany = 1;
            if (exp10 < 10000) exp10 = exp10 * 10 + (*q - '0');
        }
        if (eany) { isint = 0; p = q; }
    }
    if (eneg) exp10 = -exp10;
    while (exp10 > 0) { v *= 10; exp10--; }
    while (exp10 < 0) { v /= 10; exp10++; }
    if (neg) v = -v;
    *out = v;
    if (isint && !iovf &&
        iv <= (neg ? 0x80000000UL : 0x7FFFFFFFUL)) {
        *intflag = -1;
        *intval = neg ? -(long)iv : (long)iv;
    }
    return p;
}

/* Format |v| as ndig significant digits (no sign, no point).
   Returns decimal point position (digits before point), sign in *sign.
   Digits written to buf (NUL terminated), trailing zeros kept. */
static int fe_digits(double v, int ndig, char *buf, int *sign)
{
    int exp10 = 0, i;
    *sign = 0;
    if (v < 0) { *sign = 1; v = -v; }
    if (v == 0) {
        for (i = 0; i < ndig; i++) buf[i] = '0';
        buf[ndig] = 0;
        return 0;
    }
    while (v >= 10) { v /= 10; exp10++; }
    while (v < 1) { v *= 10; exp10--; }
    /* v in [1,10), point position = exp10+1 */
    for (i = 0; i < ndig; i++) {
        int d = (int)v;
        if (d > 9) d = 9;
        buf[i] = '0' + d;
        v = (v - d) * 10;
    }
    buf[ndig] = 0;
    /* round on next digit */
    if ((int)v >= 5) {
        i = ndig - 1;
        while (i >= 0 && buf[i] == '9') { buf[i] = '0'; i--; }
        if (i < 0) { buf[0] = '1'; exp10++; }
        else buf[i]++;
    }
    return exp10 + 1;
}

int fefunc_dispatch(int fn, unsigned long *regs, unsigned short *frame,
                  const void *args)
{
    long x = (long)regs[0], y = (long)regs[1];
    unsigned long ux = regs[0], uy = regs[1];
    int ccr = 0;
    union { double d; unsigned long long u; } du;
    double xd, yd, zd;

    switch (fn) {
    case 0x00: {    /* __LMUL */
        long long z = (long long)x * y;
        regs[0] = (unsigned long)z;
        if (z != (long)z) ccr = CCR_V | CCR_C;
        break;
    }
    case 0x01:    /* __LDIV */
        if (y == 0) ccr = CCR_Z | CCR_C;
        else if (x == -2147483647L - 1 && y == -1) {
            regs[0] = 0x7FFFFFFF; ccr = CCR_V | CCR_C;
        } else regs[0] = (unsigned long)(x / y);
        break;
    case 0x02:    /* __LMOD */
        if (y == 0) ccr = CCR_Z | CCR_C;
        else regs[0] = (unsigned long)(x % y);
        break;
    case 0x04: {    /* __UMUL */
        unsigned long long z = (unsigned long long)ux * uy;
        regs[0] = (unsigned long)z;
        if (z >> 32) ccr = CCR_V | CCR_C;
        break;
    }
    case 0x05:    /* __UDIV */
        if (uy == 0) ccr = CCR_Z | CCR_C;
        else regs[0] = ux / uy;
        break;
    case 0x06:    /* __UMOD */
        if (uy == 0) ccr = CCR_Z | CCR_C;
        else regs[0] = ux % uy;
        break;
    case 0x0C:    /* __RANDOMIZE */
        rnd_init((int)regs[0]);
        regs[0] = 0;
        break;
    case 0x0D:    /* __SRAND */
        rand_init((int)regs[0]);
        regs[0] = 0;
        break;
    case 0x0E:    /* __RAND */
        if (rand_ptr < 0) rand_init(51);
        if (rand_ptr == 54) { rand_shuffle(); rand_ptr = 0; }
        else rand_ptr++;
        regs[0] = rand_table[rand_ptr] & 0x7FFF;
        break;
    case 0x40:    /* __RND (double 0<=x<1) */
        if (rnd_ptr < 0) rnd_init(111);
        if (rnd_ptr == 54) { rnd_shuffle(); rnd_ptr = 0; }
        else rnd_ptr++;
        du.d = (double)(rnd_table[rnd_ptr] >> 8) / 16777216.0;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    case 0x10: case 0x12: case 0x14: case 0x16: {
        /* __STOL/__STOH/__STOO/__STOB: string -> int */
        const char *p = (const char *)regs[8];
        int base = fn == 0x10 ? 10 : fn == 0x12 ? 16 :
                   fn == 0x14 ? 8 : 2;
        unsigned long v = 0;
        int any = 0, ovf = 0;
        if (fn == 0x10 && (*p == '+' || *p == '-')) p++;
        for (;; p++) {
            int c = *p, digit;
            if (c >= '0' && c <= '9') digit = c - '0';
            else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
            else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
            else break;
            if (digit >= base) break;
            any = 1;
            if (v > (0xFFFFFFFFUL - digit) / (unsigned)base) ovf = 1;
            v = v * base + digit;
        }
        regs[8] = (unsigned long)p;
        if (!any) ccr = CCR_N | CCR_C;
        else if (ovf) ccr = CCR_V | CCR_C;
        else regs[0] = v;
        break;
    }
    case 0x11: case 0x13: case 0x15: case 0x17: {
        /* __LTOS/__HTOS/__OTOS/__BTOS: int -> string */
        char *p = (char *)regs[8];
        int base = fn == 0x11 ? 10 : fn == 0x13 ? 16 :
                   fn == 0x15 ? 8 : 2;
        char tmp[33];
        int i = 0;
        unsigned long v = ux;
        do {
            int digit = v % base;
            tmp[i++] = digit < 10 ? '0' + digit : 'A' + digit - 10;
            v /= base;
        } while (v);
        while (i > 0) *p++ = tmp[--i];
        *p = 0;
        regs[8] = (unsigned long)p;
        break;
    }
    case 0x1A:    /* __LTOD */
        du.d = (double)x;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    case 0x1B:    /* __DTOL */
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        regs[0] = (unsigned long)(long)du.d;
        break;
    case 0x1C: {  /* __LTOF */
        union { float f; unsigned long u; } fu;
        fu.f = (float)x;
        regs[0] = fu.u;
        break;
    }
    case 0x1D: {  /* __FTOL */
        union { float f; unsigned long u; } fu;
        fu.u = regs[0];
        regs[0] = (unsigned long)(long)fu.f;
        break;
    }
    case 0x1E: {  /* __FTOD */
        union { float f; unsigned long u; } fu;
        fu.u = regs[0];
        du.d = (double)fu.f;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    }
    case 0x1F: {  /* __DTOF */
        union { float f; unsigned long u; } fu;
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        fu.f = (float)du.d;
        regs[0] = fu.u;
        break;
    }
    case 0x20: case 0x22: {    /* __VAL / __STOD */
        const char *p = (const char *)regs[8];
        int intflag, err, base = 0;
        long intval;
        double v;
        if (fn == 0x20 && p[0] == '&' &&
            (p[1] == 'H' || p[1] == 'h' || p[1] == 'O' || p[1] == 'o' ||
             p[1] == 'B' || p[1] == 'b')) {
            base = (p[1] | 0x20) == 'h' ? 16 : (p[1] | 0x20) == 'o' ? 8 : 2;
            p += 2;
            {
                unsigned long uv = 0;
                int any = 0;
                for (;; p++) {
                    int c = *p, digit;
                    if (c >= '0' && c <= '9') digit = c - '0';
                    else if (c >= 'A' && c <= 'F') digit = c - 'A' + 10;
                    else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
                    else break;
                    if (digit >= base) break;
                    any = 1;
                    uv = uv * base + digit;
                }
                if (!any) { ccr = CCR_N | CCR_C; break; }
                v = (double)uv;
                regs[2] = 0;
                regs[3] = 0;
            }
        } else {
            p = fe_parse_double(p, &v, &intflag, &intval, &err);
            if (err) { ccr = CCR_N | CCR_C; break; }
            regs[2] = (unsigned long)(long)(short)intflag;
            regs[3] = (unsigned long)intval;
        }
        du.d = v;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        regs[8] = (unsigned long)p;
        break;
    }
    case 0x23: {    /* __DTOS */
        char *p = (char *)regs[8];
        char dig[20];
        int sign, point, i, ndig = 15;
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        point = fe_digits(du.d, ndig, dig, &sign);
        while (ndig > 1 && dig[ndig - 1] == '0') dig[--ndig] = 0;
        if (sign) *p++ = '-';
        if (point <= 0) {
            *p++ = '0'; *p++ = '.';
            for (i = 0; i < -point; i++) *p++ = '0';
            for (i = 0; i < ndig; i++) *p++ = dig[i];
        } else if (point >= ndig) {
            for (i = 0; i < ndig; i++) *p++ = dig[i];
            for (i = ndig; i < point; i++) *p++ = '0';
        } else {
            for (i = 0; i < point; i++) *p++ = dig[i];
            *p++ = '.';
            for (i = point; i < ndig; i++) *p++ = dig[i];
        }
        *p = 0;
        regs[8] = (unsigned long)p;
        break;
    }
    case 0x24: case 0x26: {    /* __ECVT / __GCVT */
        char *p = (char *)regs[8];
        char dig[40];
        int sign, point, ndig = regs[2] & 0xFF;
        if (ndig < 1) ndig = 1;
        if (ndig > 30) ndig = 30;
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        point = fe_digits(du.d, ndig, dig, &sign);
        if (fn == 0x26) {
            /* __GCVT: fixed or exponential with sign */
            char *q = p;
            int i;
            while (ndig > 1 && dig[ndig - 1] == '0') dig[--ndig] = 0;
            if (sign) *q++ = '-';
            if (point < -3 || point > ndig + 1) {
                *q++ = dig[0];
                if (ndig > 1) {
                    *q++ = '.';
                    for (i = 1; i < ndig; i++) *q++ = dig[i];
                }
                *q++ = 'E';
                {
                    int e = point - 1;
                    if (e < 0) { *q++ = '-'; e = -e; }
                    else *q++ = '+';
                    if (e >= 100) *q++ = '0' + e / 100;
                    *q++ = '0' + (e / 10) % 10;
                    *q++ = '0' + e % 10;
                }
            } else if (point <= 0) {
                *q++ = '0'; *q++ = '.';
                for (i = 0; i < -point; i++) *q++ = '0';
                for (i = 0; i < ndig; i++) *q++ = dig[i];
            } else if (point >= ndig) {
                for (i = 0; i < ndig; i++) *q++ = dig[i];
                for (i = ndig; i < point; i++) *q++ = '0';
            } else {
                for (i = 0; i < point; i++) *q++ = dig[i];
                *q++ = '.';
                for (i = point; i < ndig; i++) *q++ = dig[i];
            }
            *q = 0;
            regs[8] = (unsigned long)q;
        } else {
            int i;
            for (i = 0; i < ndig; i++) p[i] = dig[i];
            p[ndig] = 0;
        }
        regs[0] = (unsigned long)(long)point;
        regs[1] = sign;
        break;
    }
    case 0x25: {    /* __FCVT */
        char *p = (char *)regs[8];
        char dig[64];
        int sign, point, frac = regs[2] & 0xFF, ndig, i, n = 0;
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        /* enough digits to cover integer part + frac */
        {
            double av = du.d < 0 ? -du.d : du.d;
            int ip = 0;
            while (av >= 10) { av /= 10; ip++; }
            ndig = ip + 1 + frac;
            if (ndig < 1) ndig = 1;
            if (ndig > 40) ndig = 40;
        }
        point = fe_digits(du.d, ndig, dig, &sign);
        if (point <= 0) {
            /* skip leading zeros of fraction */
            int skip = -point;
            for (i = 0; i < ndig && i + skip < frac; i++)
                p[n++] = dig[i];
        } else {
            for (i = 0; i < ndig && i < point + frac; i++)
                p[n++] = dig[i];
            while (n < point + frac) p[n++] = '0';
        }
        p[n] = 0;
        regs[0] = (unsigned long)(long)point;
        regs[1] = sign;
        break;
    }
    case 0x21: {    /* __USING */
        char *p = (char *)regs[8];
        char dig[64], body[96];
        int sign, point, intdig = (int)regs[2], fracdig = (int)(regs[3] & 0xFF);
        unsigned long attr = regs[4];
        int ndig, i, n = 0, intlen;
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        ndig = intdig + fracdig + 2;
        if (ndig < 4) ndig = 4;
        if (ndig > 40) ndig = 40;
        point = fe_digits(du.d, ndig, dig, &sign);
        if (attr & 0x08) {
            /* exponential form */
            body[n++] = dig[0];
            if (fracdig > 0) {
                body[n++] = '.';
                for (i = 1; i <= fracdig && i < ndig; i++) body[n++] = dig[i];
                while (i <= fracdig) { body[n++] = '0'; i++; }
            }
            body[n++] = 'E';
            {
                int e = point - 1;
                if (e < 0) { body[n++] = '-'; e = -e; }
                else body[n++] = '+';
                body[n++] = '0' + (e / 10) % 10;
                body[n++] = '0' + e % 10;
            }
            intlen = n;
        } else {
            /* integer part */
            char ip[64];
            int ipn = 0;
            if (point <= 0) ip[ipn++] = '0';
            else {
                for (i = 0; i < point && i < ndig; i++) ip[ipn++] = dig[i];
                while (i < point) { ip[ipn++] = '0'; i++; }
            }
            /* pad to intdig */
            {
                int want = intdig;
                if (attr & 0x02) want--;    /* room for backslash */
                if ((attr & 0x10) || sign) want--;
                while (ipn < want) {
                    /* shift right */
                    int j;
                    for (j = ipn; j > 0; j--) ip[j] = ip[j - 1];
                    ip[0] = (attr & 0x01) ? '*' : ' ';
                    ipn++;
                }
            }
            if (attr & 0x02) body[n++] = '\\';
            if (sign) body[n++] = '-';
            else if (attr & 0x10) body[n++] = '+';
            for (i = 0; i < ipn; i++) {
                if ((attr & 0x04) && i > 0 && ip[i] != ' ' && ip[i] != '*' &&
                    (ipn - i) % 3 == 0)
                    body[n++] = ',';
                body[n++] = ip[i];
            }
            if (fracdig > 0 || (regs[3] & 0x80000000UL) == 0) {
                if (fracdig > 0) {
                    body[n++] = '.';
                    for (i = 0; i < fracdig; i++) {
                        int idx = point + i;
                        body[n++] = (idx >= 0 && idx < ndig) ? dig[idx] : '0';
                    }
                }
            }
            intlen = n;
        }
        if (attr & 0x20) body[n++] = sign ? '-' : '+';
        else if (attr & 0x40) body[n++] = sign ? '-' : ' ';
        body[n] = 0;
        (void)intlen;
        for (i = 0; i <= n; i++) p[i] = body[i];
        break;
    }
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C:
    case 0x2D: case 0x2E: case 0x2F: {
        /* double tst/cmp/neg/add/sub/mul/div/mod */
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        xd = du.d;
        du.u = ((unsigned long long)regs[2] << 32) | regs[3];
        yd = du.d;
        if (fn == 0x28) {           /* __DTST */
            ccr = xd < 0 ? CCR_N : xd == 0 ? CCR_Z : 0;
            break;
        }
        if (fn == 0x29) {           /* __DCMP */
            ccr = xd < yd ? CCR_N | CCR_C : xd == yd ? CCR_Z : 0;
            break;
        }
        zd = fn == 0x2A ? -xd : fn == 0x2B ? xd + yd :
             fn == 0x2C ? xd - yd : fn == 0x2D ? xd * yd :
             fn == 0x2E ? xd / yd : xd - (long)(xd / yd) * yd;
        du.d = zd;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    }
    case 0x08: {    /* __IMUL: d0:d1 = d0*d1 unsigned */
        unsigned long long z = (unsigned long long)ux * uy;
        regs[0] = (unsigned long)(z >> 32);
        regs[1] = (unsigned long)z;
        break;
    }
    case 0x09:    /* __IDIV: d0=quotient, d1=remainder */
        if (uy == 0) ccr = CCR_Z | CCR_C;
        else { regs[0] = ux / uy; regs[1] = ux % uy; }
        break;
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34:
    case 0x35: case 0x3C: case 0x3D: case 0x3E:
    case 0x4B: case 0x4C: case 0x4D: {
        /* double abs/ceil/fix/floor/frac/sgn/sqr/pi/npi/addone/subone/divtwo */
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        xd = du.d;
        if (fn == 0x30) zd = xd < 0 ? -xd : xd;
        else if (fn == 0x31) { long t = (long)xd; zd = xd > t ? t + 1 : t; }
        else if (fn == 0x32) zd = (long)xd;
        else if (fn == 0x33) { long t = (long)xd; zd = xd < t ? t - 1 : t; }
        else if (fn == 0x34) zd = xd - (long)xd;
        else if (fn == 0x35) zd = xd > 0 ? 1 : xd < 0 ? -1 : 0;
        else if (fn == 0x3C) {
            zd = xd <= 0 ? 0 : xd;
            if (zd > 0) { int i; double g = zd > 1 ? zd : 1;
                for (i = 0; i < 60; i++) g = (g + zd / g) / 2;
                zd = g; }
        }
        else if (fn == 0x3D) zd = 3.14159265358979323846;
        else if (fn == 0x3E) zd = xd * 3.14159265358979323846;
        else if (fn == 0x4B) zd = xd + 1;
        else if (fn == 0x4C) zd = xd - 1;
        else zd = xd / 2;
        du.d = zd;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    }
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C:
    case 0x5D: case 0x5E: case 0x5F: case 0x60: case 0x61:
    case 0x62: case 0x63: case 0x64: case 0x65: case 0x6C:
    case 0x6D: case 0x6E: case 0x7B: case 0x7C: case 0x7D: {
        /* float tst/cmp/neg/add/sub/mul/div/mod/abs/ceil/fix/
         * floor/frac/sgn/sqr/pi/npi/addone/subone/divtwo */
        union { float f; unsigned long u; } fu;
        float xf, yf, zf;
        fu.u = regs[0]; xf = fu.f;
        fu.u = regs[1]; yf = fu.f;
        if (fn == 0x58) { ccr = xf < 0 ? CCR_N : xf == 0 ? CCR_Z : 0; break; }
        if (fn == 0x59) { ccr = xf < yf ? CCR_N | CCR_C : xf == yf ? CCR_Z : 0; break; }
        if (fn == 0x5A) zf = -xf;
        else if (fn == 0x5B) zf = xf + yf;
        else if (fn == 0x5C) zf = xf - yf;
        else if (fn == 0x5D) zf = xf * yf;
        else if (fn == 0x5E) zf = xf / yf;
        else if (fn == 0x5F) zf = xf - (long)(xf / yf) * yf;
        else if (fn == 0x60) zf = xf < 0 ? -xf : xf;
        else if (fn == 0x61) { long t = (long)xf; zf = xf > t ? t + 1 : t; }
        else if (fn == 0x62) zf = (long)xf;
        else if (fn == 0x63) { long t = (long)xf; zf = xf < t ? t - 1 : t; }
        else if (fn == 0x64) zf = xf - (long)xf;
        else if (fn == 0x65) zf = xf > 0 ? 1 : xf < 0 ? -1 : 0;
        else if (fn == 0x6C) {
            zf = xf <= 0 ? 0 : xf;
            if (zf > 0) { int i; float g = zf > 1 ? zf : 1;
                for (i = 0; i < 40; i++) g = (g + zf / g) / 2;
                zf = g; }
        }
        else if (fn == 0x6D) zf = 3.14159265358979323846f;
        else if (fn == 0x6E) zf = xf * 3.14159265358979323846f;
        else if (fn == 0x7B) zf = xf + 1;
        else if (fn == 0x7C) zf = xf - 1;
        else zf = xf / 2;
        fu.f = zf;
        regs[0] = fu.u;
        break;
    }
    case 0x70: {    /* __FRND (float 0<=x<1) */
        union { float f; unsigned long u; } fu;
        if (rnd_ptr < 0) rnd_init(111);
        if (rnd_ptr == 54) { rnd_shuffle(); rnd_ptr = 0; }
        else rnd_ptr++;
        fu.f = (float)(rnd_table[rnd_ptr] >> 8) / 16777216.0f;
        regs[0] = fu.u;
        break;
    }
    case 0x36: case 0x37: case 0x38: case 0x39: case 0x3A:
    case 0x3B: case 0x3F: case 0x41: case 0x42: case 0x43:
    case 0x45: case 0x46: case 0x47: case 0x48: {
        /* double sin/cos/tan/atan/log/exp/power/sinh/cosh/tanh/
         * asin/acos/log10/log2 */
        du.u = ((unsigned long long)regs[0] << 32) | regs[1];
        xd = du.d;
        du.u = ((unsigned long long)regs[2] << 32) | regs[3];
        yd = du.d;
        if (fn == 0x36) zd = fe_sin(xd);
        else if (fn == 0x37) zd = fe_cos(xd);
        else if (fn == 0x38) zd = fe_sin(xd) / fe_cos(xd);
        else if (fn == 0x39) zd = fe_atan(xd);
        else if (fn == 0x3A) zd = fe_log(xd);
        else if (fn == 0x3B) zd = fe_exp(xd);
        else if (fn == 0x3F) zd = xd <= 0 ? 0 : fe_exp(yd * fe_log(xd));
        else if (fn == 0x41) zd = (fe_exp(xd) - fe_exp(-xd)) / 2;
        else if (fn == 0x42) zd = (fe_exp(xd) + fe_exp(-xd)) / 2;
        else if (fn == 0x43) { double a = fe_exp(xd), b = fe_exp(-xd); zd = (a - b) / (a + b); }
        else if (fn == 0x45) zd = fe_atan(xd / (xd >= 1 || xd <= -1 ? 1e-30 :
            ({ double g = 1 - xd * xd; int i; double r = g > 1 ? g : 1;
               for (i = 0; i < 60; i++) r = (r + g / r) / 2;
               r; })));
        else if (fn == 0x46) zd = 3.14159265358979323846 / 2 -
            fe_atan(xd / (xd >= 1 || xd <= -1 ? 1e-30 :
            ({ double g = 1 - xd * xd; int i; double r = g > 1 ? g : 1;
               for (i = 0; i < 60; i++) r = (r + g / r) / 2;
               r; })));
        else if (fn == 0x47) zd = fe_log(xd) / 2.30258509299404568402;
        else zd = fe_log(xd) / 0.69314718055994530942;
        du.d = zd;
        regs[0] = (unsigned long)(du.u >> 32);
        regs[1] = (unsigned long)du.u;
        break;
    }
    case 0x66: case 0x67: case 0x68: case 0x69: case 0x6A:
    case 0x6B: case 0x6F: case 0x71: case 0x72: case 0x73:
    case 0x75: case 0x76: case 0x77: case 0x78: {
        /* float versions of the above */
        union { float f; unsigned long u; } fu;
        double xf, yf;
        fu.u = regs[0]; xf = fu.f;
        fu.u = regs[1]; yf = fu.f;
        if (fn == 0x66) zd = fe_sin(xf);
        else if (fn == 0x67) zd = fe_cos(xf);
        else if (fn == 0x68) zd = fe_sin(xf) / fe_cos(xf);
        else if (fn == 0x69) zd = fe_atan(xf);
        else if (fn == 0x6A) zd = fe_log(xf);
        else if (fn == 0x6B) zd = fe_exp(xf);
        else if (fn == 0x6F) zd = xf <= 0 ? 0 : fe_exp(yf * fe_log(xf));
        else if (fn == 0x71) zd = (fe_exp(xf) - fe_exp(-xf)) / 2;
        else if (fn == 0x72) zd = (fe_exp(xf) + fe_exp(-xf)) / 2;
        else if (fn == 0x73) { double a = fe_exp(xf), b = fe_exp(-xf); zd = (a - b) / (a + b); }
        else if (fn == 0x75) zd = fe_atan(xf / (xf >= 1 || xf <= -1 ? 1e-30 :
            ({ double g = 1 - xf * xf; int i; double r = 1;
               for (i = 0; i < 60; i++) r = (r + g / r) / 2;
               r; })));
        else if (fn == 0x76) zd = 3.14159265358979323846 / 2 -
            fe_atan(xf / (xf >= 1 || xf <= -1 ? 1e-30 :
            ({ double g = 1 - xf * xf; int i; double r = 1;
               for (i = 0; i < 60; i++) r = (r + g / r) / 2;
               r; })));
        else if (fn == 0x77) zd = fe_log(xf) / 2.30258509299404568402;
        else zd = fe_log(xf) / 0.69314718055994530942;
        fu.f = (float)zd;
        regs[0] = fu.u;
        break;
    }
    case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4:
    case 0xE5: case 0xE6: case 0xE7: case 0xE8: case 0xE9:
    case 0xEA: case 0xEB: case 0xEC: case 0xED: case 0xEE:
    case 0xEF: case 0xF0: case 0xF1: case 0xF2: case 0xF3:
    case 0xF4: case 0xF5: case 0xF6: case 0xF7: case 0xF8:
    case 0xF9: case 0xFA: case 0xFB: case 0xFC: case 0xFD: {
        /* C-stack forms: operands at (sp), (4,sp), ... */
        unsigned long *sp = (unsigned long *)args;
        union { float f; unsigned long u; } fu;
        if (fn <= 0xE5) {
            long a = (long)sp[0], b = (long)sp[1];
            unsigned long ua = sp[0], ub = sp[1];
            if (fn == 0xE0) sp[0] = (unsigned long)(a * b);
            else if (fn == 0xE1) sp[0] = b ? (unsigned long)(a / b) : 0;
            else if (fn == 0xE2) sp[0] = b ? (unsigned long)(a % b) : 0;
            else if (fn == 0xE3) sp[0] = ua * ub;
            else if (fn == 0xE4) sp[0] = ub ? ua / ub : 0;
            else sp[0] = ub ? ua % ub : 0;
            regs[0] = sp[0];
        } else if (fn == 0xE6) {
            du.d = (double)(long)sp[0];
            sp[0] = (unsigned long)(du.u >> 32);
            sp[1] = (unsigned long)du.u;
            regs[0] = sp[0]; regs[1] = sp[1];
        } else if (fn == 0xE7) {
            du.u = ((unsigned long long)sp[0] << 32) | sp[1];
            sp[0] = (unsigned long)(long)du.d;
            regs[0] = sp[0];
        } else if (fn == 0xE8) {
            fu.f = (float)(long)sp[0];
            sp[0] = fu.u; regs[0] = sp[0];
        } else if (fn == 0xE9) {
            fu.u = sp[0];
            sp[0] = (unsigned long)(long)fu.f;
            regs[0] = sp[0];
        } else if (fn == 0xEA) {
            fu.u = sp[0];
            du.d = (double)fu.f;
            sp[0] = (unsigned long)(du.u >> 32);
            sp[1] = (unsigned long)du.u;
            regs[0] = sp[0]; regs[1] = sp[1];
        } else if (fn == 0xEB) {
            du.u = ((unsigned long long)sp[0] << 32) | sp[1];
            fu.f = (float)du.d;
            sp[0] = fu.u; regs[0] = sp[0];
        } else if (fn >= 0xEC && fn <= 0xF1) {
            du.u = ((unsigned long long)sp[0] << 32) | sp[1];
            xd = du.d;
            du.u = ((unsigned long long)sp[2] << 32) | sp[3];
            yd = du.d;
            if (fn == 0xEC) {
                ccr = xd < yd ? CCR_N | CCR_C : xd == yd ? CCR_Z : 0;
                break;
            }
            zd = fn == 0xED ? xd + yd : fn == 0xEE ? xd - yd :
                 fn == 0xEF ? xd * yd : fn == 0xF0 ? xd / yd :
                 xd - (long)(xd / yd) * yd;
            du.d = zd;
            sp[0] = (unsigned long)(du.u >> 32);
            sp[1] = (unsigned long)du.u;
            regs[0] = sp[0]; regs[1] = sp[1];
        } else if (fn >= 0xF2 && fn <= 0xF7) {
            float xf, yf, zf;
            fu.u = sp[0]; xf = fu.f;
            fu.u = sp[1]; yf = fu.f;
            if (fn == 0xF2) {
                ccr = xf < yf ? CCR_N | CCR_C : xf == yf ? CCR_Z : 0;
                break;
            }
            zf = fn == 0xF3 ? xf + yf : fn == 0xF4 ? xf - yf :
                 fn == 0xF5 ? xf * yf : fn == 0xF6 ? xf / yf :
                 xf - (long)(xf / yf) * yf;
            fu.f = zf;
            sp[0] = fu.u; regs[0] = sp[0];
        } else if (fn == 0xF8) {
            du.u = ((unsigned long long)sp[0] << 32) | sp[1];
            ccr = du.d < 0 ? CCR_N : du.d == 0 ? CCR_Z : 0;
        } else if (fn == 0xF9) {
            fu.u = sp[0];
            ccr = fu.f < 0 ? CCR_N : fu.f == 0 ? CCR_Z : 0;
        } else if (fn == 0xFA || fn == 0xFC) {
            du.u = ((unsigned long long)sp[0] << 32) | sp[1];
            du.d += fn == 0xFA ? 1 : -1;
            sp[0] = (unsigned long)(du.u >> 32);
            sp[1] = (unsigned long)du.u;
            regs[0] = sp[0]; regs[1] = sp[1];
        } else {
            fu.u = sp[0];
            fu.f += fn == 0xFB ? 1 : -1;
            sp[0] = fu.u; regs[0] = sp[0];
        }
        break;
    }
    default:
        con_printf("[fefunc %02x unimplemented]\r\n", fn);
        regs[0] = (unsigned long)-1;
        ccr = CCR_C;
        break;
    }
    frame[0] = (frame[0] & 0xFF00) | ccr;
    return (int)regs[0];
}

