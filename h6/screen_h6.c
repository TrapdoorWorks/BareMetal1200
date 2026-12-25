/*
 * Emu68's messages on the TV. The boot loader (hdmi/) has set up a 1280x720 XRGB8888 picture; this writes text into it
 * with Emu68's Topaz font (src/raspi/topaz.c), drawn 16x16: 76 columns by 42 rows, clear of a TV's cut edges.
 * At the bottom it starts again at the top: nothing is read back from the picture, which is mapped uncached.
 */

#include <stdint.h>

#include "screen_h6.h"

extern const uint32_t topaz8_charloc[];
extern const uint8_t topaz8_chardata[];

#define SCREEN_TEXT 0           /* 1 to see the messages and the speed line on the TV; the serial port has them anyway */
#define FONT_MODULO 192         /* bytes from one row of a glyph to the next */
#define COLS        76
#define ROWS        42
#define LEFT        32
#define TOP         24

static volatile uint32_t *fb;
static uint32_t line;           /* pixels in a screen line */
static uint32_t col, row;
static int escape;

/* the CPU runs big-endian; the display reads little-endian */
static inline uint32_t le(uint32_t x)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(x);
#else
    return x;
#endif
}

static void clear_row(uint32_t r)
{
    for (uint32_t y = 0; y < 16; y++)
        for (uint32_t x = 0; x < COLS * 16; x++)
            fb[(TOP + r * 16 + y) * line + LEFT + x] = 0;
}

static void new_line(void)
{
    col = 0;
    if (++row == ROWS)
        row = 0;
    /* a blank row below shows where the newest text ends */
    clear_row(row);
    clear_row(row + 1 == ROWS ? 0 : row + 1);
}

void screen_init(void *framebuffer, uint32_t width, uint32_t height)
{
    fb = framebuffer;
    line = width;
    col = row = 0;
    escape = 0;
    for (uint32_t i = 0; i < width * height; i++)
        fb[i] = 0;
}

void screen_row(uint32_t r)
{
    row = r < ROWS ? r : 0;
    col = 0;
}

void screen_putc(char chr)
{
    uint8_t c = (uint8_t)chr;

    if (!fb || !SCREEN_TEXT)
        return;
    if (escape)                /* skip terminal control sequences: ESC [ ... letter */
    {
        if (c >= '@' && c != '[')
            escape = 0;
        return;
    }
    if (c == 27)
    {
        escape = 1;
        return;
    }
    if (c == '\n')
    {
        new_line();
        return;
    }
    if (c < 32 || c > 126)
        return;
    if (col == COLS)
        new_line();

    const uint8_t *glyph = &topaz8_chardata[(topaz8_charloc[c - 32] >> 16) >> 3];
    for (uint32_t y = 0; y < 16; y++)
    {
        uint8_t bits = glyph[(y / 2) * FONT_MODULO];
        volatile uint32_t *p = &fb[(TOP + row * 16 + y) * line + LEFT + col * 16];
        for (uint32_t x = 0; x < 16; x++)
            p[x] = (bits & (0x80 >> (x / 2))) ? le(0x00ffffff) : 0;
    }
    col++;
}

void h6_screen_text(volatile uint32_t *tv, uint32_t at_col, uint32_t at_row, const char *text, int marked)
{
    uint32_t ink = le(marked ? 0x00000060 : 0x00ffffff), paper = le(marked ? 0x00ffffff : 0x00000060);

    for (; *text && at_col < COLS; text++, at_col++)
    {
        uint8_t c = (uint8_t)*text;
        if (c < 32 || c > 126)
            c = '?';
        const uint8_t *glyph = &topaz8_chardata[(topaz8_charloc[c - 32] >> 16) >> 3];
        for (uint32_t y = 0; y < 16; y++)
        {
            uint8_t bits = glyph[(y / 2) * FONT_MODULO];
            volatile uint32_t *p = &tv[(TOP + at_row * 16 + y) * 1280 + LEFT + at_col * 16];
            for (uint32_t x = 0; x < 16; x++)
                p[x] = (bits & (0x80 >> (x / 2))) ? ink : paper;
        }
    }
}
