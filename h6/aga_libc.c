/* What the AGA chip core (aga/machine/core, from EMU68AGA Bare Metal) takes from a C library; Emu68 has none.
 * memcpy and memset are Emu68's own. */
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>

#include "support.h"
#include "tlsf.h"

extern void *tlsf;

void *calloc(size_t n, size_t size)
{
    void *p;

    if (size && n > (size_t)-1 / size) return NULL;
    p = tlsf_malloc(tlsf, n * size);
    if (p) memset(p, 0, n * size);
    return p;
}

void free(void *p)
{
    if (p) tlsf_free(tlsf, p);
}

struct bounded { char *at; size_t left; int count; };

static void put_bounded(void *d, char c)
{
    struct bounded *b = d;

    if (!c) return;
    b->count++;
    if (b->left > 1) { *b->at++ = c; b->left--; }
}

/* what the compiler turns vsnprintf into */
int __vsnprintf_chk(char *s, size_t max, int flag, size_t size, const char *format, va_list args)
{
    struct bounded b = { s, max, 0 };

    (void)flag;
    (void)size;
    vkprintf_pc(put_bounded, &b, format, args);
    if (max) *b.at = 0;
    return b.count;
}
