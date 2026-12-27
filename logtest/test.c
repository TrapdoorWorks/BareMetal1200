/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "log_h6.h"

int main(void)
{
    static char out[H6_LOG_SIZE + 16];
    uint32_t first;

    assert(h6_log_read(0, out, sizeof out, &first) == 0 && first == 0);
    for (const char *p = "hello"; *p; p++)
        h6_log_put(*p);
    assert(h6_log_read(0, out, sizeof out, &first) == 5 && !memcmp(out, "hello", 5) && first == 0);
    assert(h6_log_read(2, out, 2, &first) == 2 && !memcmp(out, "ll", 2) && first == 2);
    assert(h6_log_read(5, out, sizeof out, &first) == 0 && first == 5);
    /* a position from before a restart, beyond the end: everything there is */
    assert(h6_log_read(900, out, sizeof out, &first) == 5 && first == 0);
    for (uint32_t i = 0; i < H6_LOG_SIZE + 100; i++)
        h6_log_put((char)('a' + i % 26));
    uint32_t n = h6_log_read(0, out, sizeof out, &first);
    assert(n == H6_LOG_SIZE && first == 105);
    assert(out[n - 1] == 'a' + (H6_LOG_SIZE + 99) % 26);
    puts("log: all passed");
    return 0;
}
