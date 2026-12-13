/* Minimal C library for Halfling68k (freestanding).
 * Compiled with -fno-builtin so these do not call themselves. */
#include "minilibc.h"

void *memcpy(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    while (n--)
        *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst;
    const unsigned char *s = src;
    if (d < s) {
        while (n--)
            *d++ = *s++;
    } else {
        d += n;
        s += n;
        while (n--)
            *--d = *--s;
    }
    return dst;
}

void *memset(void *dst, int c, size_t n)
{
    unsigned char *d = dst;
    while (n--)
        *d++ = (unsigned char)c;
    return dst;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = a, *q = b;
    while (n--) {
        if (*p != *q)
            return *p - *q;
        p++;
        q++;
    }
    return 0;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

char *strcpy(char *dst, const char *src)
{
    char *d = dst;
    while ((*d++ = *src++) != 0)
        ;
    return dst;
}

char *strncpy(char *dst, const char *src, size_t n)
{
    size_t i;
    for (i = 0; i < n && src[i]; i++)
        dst[i] = src[i];
    for (; i < n; i++)
        dst[i] = 0;
    return dst;
}

char *strcat(char *dst, const char *src)
{
    strcpy(dst + strlen(dst), src);
    return dst;
}

char *strncat(char *dst, const char *src, size_t n)
{
    char *d = dst + strlen(dst);
    size_t i;
    for (i = 0; i < n && src[i]; i++)
        d[i] = src[i];
    d[i] = 0;
    return dst;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int tolower_(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

int strcasecmp(const char *a, const char *b)
{
    while (*a && tolower_((unsigned char)*a) == tolower_((unsigned char)*b)) {
        a++;
        b++;
    }
    return tolower_((unsigned char)*a) - tolower_((unsigned char)*b);
}

int strncasecmp(const char *a, const char *b, size_t n)
{
    while (n && *a &&
           tolower_((unsigned char)*a) == tolower_((unsigned char)*b)) {
        a++;
        b++;
        n--;
    }
    if (!n)
        return 0;
    return tolower_((unsigned char)*a) - tolower_((unsigned char)*b);
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c)
            return (char *)s;
        if (*s == 0)
            return NULL;
    }
}

char *strrchr(const char *s, int c)
{
    const char *last = NULL;
    for (;; s++) {
        if (*s == (char)c)
            last = s;
        if (*s == 0)
            return (char *)last;
    }
}

int atoi(const char *s)
{
    int v = 0, sign = 1;
    while (*s == ' ' || *s == '\t')
        s++;
    if (*s == '-') {
        sign = -1;
        s++;
    } else if (*s == '+') {
        s++;
    }
    while (*s >= '0' && *s <= '9')
        v = v * 10 + (*s++ - '0');
    return v * sign;
}

/* ---- small printf: %d %i %u %x %X %s %c %% with width, 0-pad, '-'
 * and 'l' length modifier ---- */

static char *fmt_num(char *out, unsigned long v, int base, int upper,
             int width, int zeropad, int left, int neg)
{
    char tmp[24];
    int i = 0, len, pad;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    if (v == 0)
        tmp[i++] = '0';
    while (v) {
        tmp[i++] = digits[v % base];
        v /= base;
    }
    len = i + (neg ? 1 : 0);
    pad = width > len ? width - len : 0;
    if (!left && !zeropad)
        while (pad--)
            *out++ = ' ';
    if (neg)
        *out++ = '-';
    if (!left && zeropad)
        while (pad--)
            *out++ = '0';
    while (i > 0)
        *out++ = tmp[--i];
    if (left)
        while (pad--)
            *out++ = ' ';
    return out;
}

int vsprintf(char *buf, const char *fmt, va_list ap)
{
    char *out = buf;

    while (*fmt) {
        int width = 0, zeropad = 0, left = 0, islong = 0;
        if (*fmt != '%') {
            *out++ = *fmt++;
            continue;
        }
        fmt++;            /* skip '%' */
        if (*fmt == '-') {
            left = 1;
            fmt++;
        }
        if (*fmt == '0') {
            zeropad = 1;
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9')
            width = width * 10 + (*fmt++ - '0');
        if (*fmt == 'l') {
            islong = 1;
            fmt++;
        }
        switch (*fmt) {
        case 'd':
        case 'i': {
            long v = islong ? va_arg(ap, long) : va_arg(ap, int);
            out = fmt_num(out, v < 0 ? (unsigned long)-v
                         : (unsigned long)v,
                      10, 0, width, zeropad, left, v < 0);
            break;
        }
        case 'u': {
            unsigned long v = islong ? va_arg(ap, unsigned long)
                         : va_arg(ap, unsigned int);
            out = fmt_num(out, v, 10, 0, width, zeropad, left, 0);
            break;
        }
        case 'x':
        case 'X': {
            unsigned long v = islong ? va_arg(ap, unsigned long)
                         : va_arg(ap, unsigned int);
            out = fmt_num(out, v, 16, *fmt == 'X',
                      width, zeropad, left, 0);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            int len, pad;
            if (!s)
                s = "(null)";
            len = (int)strlen(s);
            pad = width > len ? width - len : 0;
            if (!left)
                while (pad--)
                    *out++ = ' ';
            while (*s)
                *out++ = *s++;
            if (left)
                while (pad--)
                    *out++ = ' ';
            break;
        }
        case 'c':
            *out++ = (char)va_arg(ap, int);
            break;
        case '%':
            *out++ = '%';
            break;
        case '\0':
            fmt--;        /* trailing '%': stop */
            break;
        default:
            *out++ = '%';
            *out++ = *fmt;
            break;
        }
        if (*fmt)
            fmt++;
    }
    *out = 0;
    return (int)(out - buf);
}

int sprintf(char *buf, const char *fmt, ...)
{
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsprintf(buf, fmt, ap);
    va_end(ap);
    return n;
}
