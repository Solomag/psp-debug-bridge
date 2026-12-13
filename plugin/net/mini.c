/*
 * The few C library functions the network module and zlib need. Linking
 * newlib instead added ~200 KB (threads, scanf, time zones, descriptor pool),
 * too much for games that leave ~0.5 MB free.
 */
#include <stddef.h>
#include <stdarg.h>

void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *a = d;
    const unsigned char *b = s;
    if ((((unsigned)a | (unsigned)b | n) & 3) == 0) {
        unsigned *wa = d;
        const unsigned *wb = s;
        for (n >>= 2; n; n--) *wa++ = *wb++;
        return d;
    }
    while (n--) *a++ = *b++;
    return d;
}

void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *a = d;
    const unsigned char *b = s;
    if (a == b || n == 0) return d;
    if (a < b) { while (n--) *a++ = *b++; }
    else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}

void *memset(void *d, int c, size_t n)
{
    unsigned char *a = d;
    while (n--) *a++ = (unsigned char)c;
    return d;
}

int memcmp(const void *x, const void *y, size_t n)
{
    const unsigned char *a = x, *b = y;
    for (; n; n--, a++, b++)
        if (*a != *b) return *a - *b;
    return 0;
}

size_t strlen(const char *s)
{
    const char *p = s;
    while (*p) p++;
    return p - s;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return NULL;
    }
}

char *strncpy(char *d, const char *s, size_t n)
{
    size_t i = 0;
    for (; i < n && s[i]; i++) d[i] = s[i];
    for (; i < n; i++) d[i] = 0;
    return d;
}

int atoi(const char *s)
{
    int v = 0, neg = 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0');
    return neg ? -v : v;
}

/* zlib only calls these when no zalloc is given; ours always gives one */
void *malloc(size_t n) { (void)n; return NULL; }
void *calloc(size_t a, size_t b) { (void)a; (void)b; return NULL; }
void free(void *p) { (void)p; }

/* %s %c %d %u %x %X, optional width with 0 padding */
int vsnprintf(char *out, size_t max, const char *f, va_list ap)
{
    size_t n = 0;
    if (!max) return 0;
    for (; *f; f++) {
        if (*f != '%') { if (n + 1 < max) out[n] = *f; n++; continue; }
        f++;
        int zero = 0, width = 0;
        if (*f == '0') { zero = 1; f++; }
        while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        char tmp[16];
        const char *s = tmp;
        int k = 0;
        if (*f == 's') { s = va_arg(ap, const char *); if (!s) s = "(null)"; k = strlen(s); }
        else if (*f == 'c') { tmp[0] = (char)va_arg(ap, int); k = 1; }
        else if (*f == 'd' || *f == 'u' || *f == 'x' || *f == 'X') {
            unsigned v;
            int neg = 0, base = (*f == 'x' || *f == 'X') ? 16 : 10;
            if (*f == 'd') { int iv = va_arg(ap, int); if (iv < 0) { neg = 1; v = -iv; } else v = iv; }
            else v = va_arg(ap, unsigned);
            char r[12];
            int m = 0;
            do { int d = v % base; r[m++] = d < 10 ? '0' + d : (*f == 'x' ? 'a' : 'A') + d - 10; v /= base; } while (v);
            if (neg) tmp[k++] = '-';
            while (m + k < width) tmp[k++] = zero ? '0' : ' ';
            while (m) tmp[k++] = r[--m];
        } else { tmp[0] = *f; k = 1; if (!*f) break; }
        for (int i = 0; i < k; i++) { if (n + 1 < max) out[n] = s[i]; n++; }
    }
    out[n < max ? n : max - 1] = 0;
    return (int)n;
}

int snprintf(char *out, size_t max, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    int n = vsnprintf(out, max, f, ap);
    va_end(ap);
    return n;
}
