/*
 * What lwIP takes from a C library and Emu68 may not have. Weak: a real one elsewhere in the image wins.
 * memcpy, memmove, memset, strlen and strncmp are Emu68's own (src/support.c).
 */
#include <stddef.h>

__attribute__((weak)) int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *p = a, *q = b;

    for (; n; n--, p++, q++)
        if (*p != *q)
            return *p - *q;
    return 0;
}

/* netif_find() reads an interface's number with atoi(), which this C library's headers turn into this */
__attribute__((weak)) long __isoc23_strtol(const char *s, char **end, int base)
{
    long n = 0;

    (void)base;                                 /* only ever 10 here */
    for (; *s >= '0' && *s <= '9'; s++)
        n = n * 10 + (*s - '0');
    if (end)
        *end = (char *)s;
    return n;
}
