/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The graphics card: a 64 KB Zorro II board with uaegfx.card in its diagnostic area (uaegfx/uaegfx.s) and registers
 * the library writes to. The Amiga draws into the card's memory by itself; here the card is told which part of
 * it to show, and in which colours, and h6_rtg_show() puts that on the TV. The blits are done here too, as the Amiga's
 * graphics software draws nothing where the card has none. The pointer is the card's,
 * laid over the picture as it goes to the TV. No line drawing.
 */

#include <stdint.h>
#include "rtg_h6.h"
#include "uaegfx_rom.h"
#include "support.h"

#define DIAG_AT         0x0100          /* the diagnostic area in the board: er_InitDiagVec below */
#define REG_ARGS        0x4000          /* as in uaegfx.s */
#define REG_CALL        0x4030
#define REG_RESULT      0x4034
#define REG_MEMORY      0x4038          /* how much memory the card has */

/* RGBFTYPE: the formats the card offers */
#define RGB_CLUT        1
#define RGB_R5G6B5PC    4
#define RGB_B8G8R8A8    9
#define RGB_FORMATS     (1u << RGB_CLUT | 1u << RGB_R5G6B5PC | 1u << RGB_B8G8R8A8)

/* autoconfig, as board_nibbles in start_h6.c; all but the first two are upside down */
const uint8_t h6_rtg_nibbles[0x30] = {
    /* 00 */ 0xd, 0x1,                             /* Zorro II, with a diagnostic area; 64 KB */
    /* 04 */ 0xe, 0xe,                             /* product 0x11 */
    /* 08 */ 0xf, 0xf, 0xf, 0xf,                   /* not memory */
    /* 10 */ 0x9, 0x2, 0x8, 0xc,                   /* manufacturer 0x6d73 */
    /* 18 */ 0xe, 0x1, 0xf, 0x5, 0x1, 0x4, 0x9, 0x6,
    /* 28 */ 0xf, 0xe, 0xf, 0xf,                   /* er_InitDiagVec 0x0100 */
    /* 30 */ 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf, 0xf,
};

/* the BoardInfo's functions by their places, from SetSwitch */
enum {
    SET_SWITCH, SET_COLOR_ARRAY, SET_DAC, SET_GC, SET_PANNING, CALCULATE_BYTES_PER_ROW, CALCULATE_MEMORY,
    GET_COMPATIBLE_FORMATS, SET_DISPLAY, RESOLVE_PIXEL_CLOCK, GET_PIXEL_CLOCK, SET_CLOCK, SET_MEMORY_MODE,
    SET_WRITE_MASK, SET_CLEAR_MASK, SET_READ_PLANE, WAIT_VERTICAL_SYNC, SET_INTERRUPT, WAIT_BLITTER,
    BLIT_PLANAR_TO_CHUNKY = 23, FILL_RECT = 25, INVERT_RECT = 27, BLIT_RECT = 29, BLIT_TEMPLATE = 31,
    BLIT_PATTERN = 33, BLIT_NO_MASK = 37, BLIT_PLANAR_TO_DIRECT = 39, SET_SPRITE = 59, SET_SPRITE_POSITION,
    SET_SPRITE_IMAGE, SET_SPRITE_COLOR, FUNCTIONS
};

static const char *const names[FUNCTIONS] = {
    "SetSwitch", "SetColorArray", "SetDAC", "SetGC", "SetPanning", "CalculateBytesPerRow", "CalculateMemory",
    "GetCompatibleFormats", "SetDisplay", "ResolvePixelClock", "GetPixelClock", "SetClock", "SetMemoryMode",
    "SetWriteMask", "SetClearMask", "SetReadPlane", "WaitVerticalSync", "SetInterrupt", "WaitBlitter",
    [23] = "BlitPlanar2Chunky", [25] = "FillRect", [27] = "InvertRect", [29] = "BlitRect", [31] = "BlitTemplate",
    [33] = "BlitPattern", [37] = "BlitRectNoMask", [39] = "BlitPlanar2Direct", [59] = "SetSprite", [60] = "SetSpritePosition",
    [61] = "SetSpriteImage", [62] = "SetSpriteColor"
};

/* the registers of the call being made */
enum { D0, D1, D2, D3, D4, D5, D6, D7, A0, A1, A2, A3, ARGS };

static uint32_t base, args[ARGS], result;

#define TV_W            1280
#define TV_H            720
#define BI_CLUT         578             /* in the BoardInfo: 256 colours, three bytes each */
#define MODE_WIDTH      18              /* in a ModeInfo */
#define MODE_HEIGHT     20
#define BI_XOFFSET      566             /* of the picture shown in the bitmap */
#define BI_YOFFSET      568
#define BI_MOUSEX       1382
#define BI_MOUSEY       1384
#define BI_MOUSEWIDTH   1386            /* bytes */
#define BI_MOUSEHEIGHT  1387
#define BI_MOUSEIMAGE   1390

#define SPRITE_WIDE     16
#define SPRITE_HIGH     64

/* the pointer: two bits a dot, 0 lets the picture through */
static struct {
    volatile int on;
    volatile int x, y;
    volatile uint32_t height;
    uint8_t dot[SPRITE_HIGH][SPRITE_WIDE];
    uint32_t colour[4];                 /* as the TV takes a pixel; 0 is not used */
} sprite;

/* what to show: set by the Amiga through the functions, read by the core that draws */
static struct {
    volatile int on, visible;           /* switched to the card; not blanked */
    volatile uint32_t width, height;    /* of the mode */
    volatile uint32_t start, pitch;     /* of the picture in the card's memory, in bytes */
    volatile uint32_t format;
    uint32_t palette[256];              /* as the TV takes a pixel */
} show;
static const uint8_t *vram;
static uint32_t vram_size;

void h6_rtg_reset(void)
{
    base = result = 0;
    for (int i = 0; i < ARGS; i++)
        args[i] = 0;
    show.on = show.visible = 0;
    show.width = show.height = 0;
    sprite.on = 0;
}

void h6_rtg_memory(const void *memory, uint32_t size)
{
    vram = memory;
    vram_size = size;
}

/* a little-endian word for the TV, whichever way round this processor is */
static uint32_t tv_word(uint32_t v)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(v);
#else
    return v;
#endif
}

static uintptr_t fast32;
static uint32_t fast32_at, fast32_size;

void h6_rtg_fast32(uintptr_t memory, uint32_t address, uint32_t length)
{
    fast32 = memory;
    fast32_at = address;
    fast32_size = length;
}

/* where chip memory and the fast memory above it end: beyond that an address is nobody's, for this processor too */
static uint32_t amiga_top = 0xa00000;

void h6_rtg_amiga(uint32_t top)
{
    amiga_top = top;
}

/* the Amiga's own memory, where its addresses are ours: chip memory, the fast memory above it, and Zorro III's */
static const uint8_t *guest(uint32_t address, uint32_t length)
{
    if (address >= fast32_at && address - fast32_at < fast32_size)
        return length <= fast32_size - (address - fast32_at) ? (const uint8_t *)(fast32 + (address - fast32_at)) : 0;
    return address >= 0x400 && address < amiga_top && length <= amiga_top - address ?
           (const uint8_t *)(uintptr_t)address : 0;
}

void h6_rtg_placed(uint32_t address)
{
    base = address;
    kprintf("[H6] graphics card at 0x%08x\n", address);
}

int h6_rtg_address(uint64_t far)
{
    return base && far >= base && far < base + 0x10000u;
}

uint64_t h6_rtg_read(uint64_t far, int size)
{
    uint64_t v = 0;

    for (int i = 0; i < size && i < 8; i++) {
        uint32_t reg = (uint32_t)(far + i) - base, at = reg - DIAG_AT;
        uint8_t byte = 0;
        if (at < sizeof uaegfx_rom)
            byte = uaegfx_rom[at];
        else if (reg - REG_RESULT < 4)
            byte = (uint8_t)(result >> (24 - 8 * (reg - REG_RESULT)));
        else if (reg - REG_MEMORY < 4)
            byte = (uint8_t)(vram_size >> (24 - 8 * (reg - REG_MEMORY)));
        v = v << 8 | byte;
    }
    return v;
}

/* ---- blits ----------------------------------------------------------------------------------------------------- */

static int extrom;

void h6_rtg_extrom(int there)
{
    extrom = there;
}

/* memory a blit may touch: the card's, the Amiga's own, and for reading its ROMs, where the fonts are */
static uint8_t *memory(uint32_t address, uint64_t length, int write)
{
    if (address >= H6_VRAM_ADDR && address - H6_VRAM_ADDR < vram_size)
        return vram && length <= vram_size - (address - H6_VRAM_ADDR) ?
               (uint8_t *)vram + (address - H6_VRAM_ADDR) : 0;
    if (address >= fast32_at && address - fast32_at < fast32_size)
        return length <= fast32_size - (address - fast32_at) ? (uint8_t *)(fast32 + (address - fast32_at)) : 0;
    if (address >= 0x400 && address < amiga_top && length <= amiga_top - address)
        return (uint8_t *)(uintptr_t)address;
    if (!write && address >= 0xf80000 && address < 0x1000000 && length <= 0x1000000 - address)
        return (uint8_t *)(uintptr_t)address;
    if (!write && extrom && ((address & ~0x7ffffu) == 0xe00000 || (address & ~0x7ffffu) == 0xf00000) &&
        length <= 0x80000 - (address & 0x7ffff))
        return (uint8_t *)(uintptr_t)address;
    return 0;
}

static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return be16(p) << 16 | be16(p + 2); }

/* a rectangle of the picture a struct RenderInfo describes: where its first pixel is, or 0 */
typedef struct { uint8_t *at; uint32_t pitch, bytes; } rect_t;

static int rectangle(uint32_t info, uint32_t x, uint32_t y, uint32_t w, uint32_t h, rect_t *r)
{
    const uint8_t *ri = memory(info, 12, 0);

    if (!ri || !w || !h || x > 0x7fff || y > 0x7fff || w > 0x7fff || h > 0x7fff)
        return 0;
    uint32_t format = be32(ri + 8);
    r->pitch = be16(ri + 4);
    r->bytes = format == RGB_CLUT ? 1 : format == RGB_R5G6B5PC ? 2 : 4;
    uint64_t first = (uint64_t)y * r->pitch + (uint64_t)x * r->bytes;
    uint64_t length = (uint64_t)(h - 1) * r->pitch + (uint64_t)w * r->bytes;
    if (first > 0x1000000)
        return 0;
    r->at = memory(be32(ri) + (uint32_t)first, length, 1);
    return r->at != 0;
}

/* a pen is the pixel as the Amiga would write it, its high byte first */
static void put(uint8_t *p, uint32_t pen, uint32_t bytes, uint32_t mask)
{
    if (bytes == 1) {
        *p = (uint8_t)((*p & ~mask) | (pen & mask));
        return;
    }
    for (uint32_t i = 0; i < bytes; i++)
        p[i] = (uint8_t)(pen >> (8 * (bytes - 1 - i)));
}

static void invert(uint8_t *p, uint32_t bytes, uint32_t mask)
{
    if (bytes == 1)
        *p ^= (uint8_t)mask;
    else
        for (uint32_t i = 0; i < bytes; i++)
            p[i] ^= 0xff;
}

/* a blitter's logic: op's four bits say what comes of each pair of source and destination bits */
static uint32_t combine(uint32_t op, uint32_t s, uint32_t d)
{
    return (op & 8 ? s & d : 0) | (op & 4 ? s & ~d : 0) | (op & 2 ? ~s & d : 0) | (op & 1 ? ~s & ~d : 0);
}

static void fill_rect(void)
{
    rect_t r;

    if (!rectangle(args[A1], args[D0] & 0xffff, args[D1] & 0xffff, args[D2] & 0xffff, args[D3] & 0xffff, &r))
        return;
    for (uint32_t y = 0; y < (args[D3] & 0xffff); y++)
        for (uint32_t x = 0; x < (args[D2] & 0xffff); x++)
            put(r.at + y * r.pitch + x * r.bytes, args[D4], r.bytes, args[D5] & 0xff);
}

static void invert_rect(void)
{
    rect_t r;

    if (!rectangle(args[A1], args[D0] & 0xffff, args[D1] & 0xffff, args[D2] & 0xffff, args[D3] & 0xffff, &r))
        return;
    for (uint32_t y = 0; y < (args[D3] & 0xffff); y++)
        for (uint32_t x = 0; x < (args[D2] & 0xffff); x++)
            invert(r.at + y * r.pitch + x * r.bytes, r.bytes, args[D4] & 0xff);
}

/* from one rectangle to another, which may lie over each other */
static void copy_rect(const rect_t *from, const rect_t *to, uint32_t w, uint32_t h, uint32_t op, uint32_t mask)
{
    int backwards = to->at > from->at;
    uint32_t line = w * to->bytes;

    for (uint32_t j = 0; j < h; j++) {
        uint32_t y = backwards ? h - 1 - j : j;
        const uint8_t *s = from->at + y * from->pitch;
        uint8_t *d = to->at + y * to->pitch;
        for (uint32_t i = 0; i < line; i++) {
            uint32_t x = backwards ? line - 1 - i : i;
            uint32_t m = to->bytes == 1 ? mask : 0xff;
            d[x] = (uint8_t)((d[x] & ~m) | (combine(op, s[x], d[x]) & m));
        }
    }
}

static void blit_rect(uint32_t from_info, uint32_t to_info, uint32_t op, uint32_t mask)
{
    uint32_t w = args[D4] & 0xffff, h = args[D5] & 0xffff;
    rect_t from, to;

    if (rectangle(from_info, args[D0] & 0xffff, args[D1] & 0xffff, w, h, &from) &&
        rectangle(to_info, args[D2] & 0xffff, args[D3] & 0xffff, w, h, &to) && from.bytes == to.bytes)
        copy_rect(&from, &to, w, h, op, mask);
}

/* a one bit picture drawn in the pens: text, mostly */
static void draw_bit(uint8_t *p, const rect_t *r, int bit, uint32_t mode, uint32_t fg, uint32_t bg, uint32_t mask)
{
    if (mode & 4)                       /* INVERSVID */
        bit = !bit;
    if (mode & 2) {                     /* COMPLEMENT */
        if (bit)
            invert(p, r->bytes, mask);
    } else if (bit) {
        put(p, fg, r->bytes, mask);
    } else if (mode & 1) {              /* JAM2 */
        put(p, bg, r->bytes, mask);
    }
}

static void blit_template(void)
{
    uint32_t w = args[D2] & 0xffff, h = args[D3] & 0xffff;
    const uint8_t *t = memory(args[A2], 16, 0);
    rect_t r;

    if (!t || !rectangle(args[A1], args[D0] & 0xffff, args[D1] & 0xffff, w, h, &r))
        return;
    uint32_t pitch = (uint32_t)(int16_t)be16(t + 4), offset = t[6], mode = t[7];
    uint32_t fg = be32(t + 8), bg = be32(t + 12);
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *bits = memory(be32(t) + y * pitch, (offset + w + 7) / 8, 0);
        for (uint32_t x = 0; bits && x < w; x++)
            draw_bit(r.at + y * r.pitch + x * r.bytes, &r,
                     bits[(offset + x) / 8] >> (7 - (offset + x) % 8) & 1, mode, fg, bg, args[D4] & 0xff);
    }
}

/* the same with a pattern 16 wide and a power of two high, repeated */
static void blit_pattern(void)
{
    uint32_t w = args[D2] & 0xffff, h = args[D3] & 0xffff;
    const uint8_t *t = memory(args[A2], 18, 0);
    rect_t r;

    if (!t || t[16] > 15 || !rectangle(args[A1], args[D0] & 0xffff, args[D1] & 0xffff, w, h, &r))
        return;
    uint32_t xoff = be16(t + 4), yoff = be16(t + 6), rows = 1u << t[16], mode = t[17];
    uint32_t fg = be32(t + 8), bg = be32(t + 12);
    const uint8_t *words = memory(be32(t), 2 * rows, 0);
    if (!words)
        return;
    for (uint32_t y = 0; y < h; y++) {
        uint32_t bits = be16(words + 2 * ((y + yoff) & (rows - 1)));
        for (uint32_t x = 0; x < w; x++)
            draw_bit(r.at + y * r.pitch + x * r.bytes, &r, bits >> (15 - ((x + xoff) & 15)) & 1, mode, fg, bg,
                     args[D4] & 0xff);
    }
}

/*
 * From an Amiga bitmap, one bit a plane, to pixels: colour numbers as they are, or through a table (direct) to the
 * pixels of a deeper screen. A plane at address 0 is all noughts, at -1 all ones.
 */
static void planar(int direct)
{
    uint32_t sx = args[D0] & 0xffff, sy = args[D1] & 0xffff, w = args[D4] & 0xffff, h = args[D5] & 0xffff;
    const uint8_t *bm = memory(args[A1], 40, 0);
    const uint8_t *map = direct ? memory(args[A3], 4 + 4 * 256, 0) : 0;
    rect_t to;

    if (!bm || (direct && !map) || !rectangle(args[A2], args[D2] & 0xffff, args[D3] & 0xffff, w, h, &to))
        return;
    uint32_t pitch = be16(bm), depth = bm[5] > 8 ? 8 : bm[5], mask = args[D7] & 0xff;
    uint32_t op = args[D6] & 0xff;
    if (op > 15)
        op >>= 4;                       /* a blitter minterm: 0xc0 is a copy */

    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *plane[8];
        uint32_t ones = 0;
        for (uint32_t n = 0; n < depth; n++) {
            uint32_t at = be32(bm + 8 + 4 * n);
            plane[n] = 0;
            if (at == 0xffffffff)
                ones |= 1u << n;
            else if (at)
                plane[n] = memory(at + (sy + y) * pitch, (sx + w + 7) / 8, 0);
        }
        uint8_t *d = to.at + y * to.pitch;
        for (uint32_t x = 0; x < w; x++, d += to.bytes) {
            uint32_t colour = ones, bit = sx + x;
            for (uint32_t n = 0; n < depth; n++)
                if (plane[n])
                    colour |= (uint32_t)(plane[n][bit / 8] >> (7 - bit % 8) & 1) << n;
            if (direct)
                put(d, be32(map + 4 + 4 * colour), to.bytes, 0xff);
            else if (to.bytes == 1)
                *d = (uint8_t)((*d & ~mask) | (combine(op, colour, *d) & mask));
        }
    }
}

static void sprite_position(void)
{
    const uint8_t *bi = guest(args[A0], BI_MOUSEIMAGE + 4);

    if (!bi)
        return;
    sprite.x = (int16_t)(be16(bi + BI_MOUSEX) - be16(bi + BI_XOFFSET));
    sprite.y = (int16_t)(be16(bi + BI_MOUSEY) - be16(bi + BI_YOFFSET));
}

/* as an Amiga sprite: two words of control, then two words a line, the low bit's and the high bit's */
static void sprite_image(void)
{
    const uint8_t *bi = guest(args[A0], BI_MOUSEIMAGE + 4);

    if (!bi)
        return;
    uint32_t height = bi[BI_MOUSEHEIGHT] < SPRITE_HIGH ? bi[BI_MOUSEHEIGHT] : SPRITE_HIGH;
    const uint8_t *image = memory(be32(bi + BI_MOUSEIMAGE), 4 + 4 * height, 0);
    if (!image)
        height = 0;
    for (uint32_t y = 0; y < height; y++) {
        uint32_t low = be16(image + 4 + 4 * y), high = be16(image + 6 + 4 * y);
        for (uint32_t x = 0; x < SPRITE_WIDE; x++)
            sprite.dot[y][x] = (uint8_t)((low >> (15 - x) & 1) | (high >> (15 - x) & 1) << 1);
    }
    sprite.height = height;
}

static void call(uint32_t function)
{
    static uint8_t seen[FUNCTIONS];

    result = 0;
    switch (function) {
    case SET_SWITCH:                    /* d0: the card or the chips; answers with what it was */
        result = (uint32_t)show.on;
        show.on = (args[D0] & 0xffff) != 0;
        break;
    case SET_COLOR_ARRAY: {             /* d0: the first, d1: how many, from the BoardInfo at a0 */
        uint32_t first = args[D0] & 0xffff, count = args[D1] & 0xffff;
        const uint8_t *c = guest(args[A0] + BI_CLUT, 768);
        for (uint32_t i = first; c && i < first + count && i < 256; i++)
            show.palette[i] = tv_word((uint32_t)c[3 * i] << 16 | (uint32_t)c[3 * i + 1] << 8 | c[3 * i + 2]);
        break;
    }
    case SET_GC: {                      /* a1: the ModeInfo */
        const uint8_t *m = guest(args[A1], 48);
        if (m) {
            show.width = (uint32_t)m[MODE_WIDTH] << 8 | m[MODE_WIDTH + 1];
            show.height = (uint32_t)m[MODE_HEIGHT] << 8 | m[MODE_HEIGHT + 1];
        }
        break;
    }
    case SET_PANNING: {                 /* a1: the picture, d0: its width in pixels, d1, d2: from where, d7: format */
        uint32_t bytes = args[D7] == RGB_CLUT ? 1 : args[D7] == RGB_R5G6B5PC ? 2 : 4;
        uint32_t pitch = (args[D0] & 0xffff) * bytes;
        show.pitch = pitch;
        show.format = args[D7];
        show.start = args[A1] - H6_VRAM_ADDR + (args[D2] & 0xffff) * pitch + (args[D1] & 0xffff) * bytes;
        break;
    }
    case SET_DISPLAY:                   /* d0: seen or blanked */
        show.visible = (args[D0] & 0xffff) != 0;
        break;
    case SET_SPRITE:                    /* d0: shown or not */
        sprite.on = (args[D0] & 0xffff) != 0;
        break;
    case SET_SPRITE_POSITION:
        sprite_position();
        break;
    case SET_SPRITE_IMAGE:
        sprite_image();
        sprite_position();
        break;
    case SET_SPRITE_COLOR:              /* d0: which of the three; d1, d2, d3: red, green, blue */
        if ((args[D0] & 0xff) < 3)
            sprite.colour[(args[D0] & 0xff) + 1] =
                tv_word((args[D1] & 0xff) << 16 | (args[D2] & 0xff) << 8 | (args[D3] & 0xff));
        break;
    case FILL_RECT:
        fill_rect();
        break;
    case INVERT_RECT:
        invert_rect();
        break;
    case BLIT_RECT:                     /* a1: one picture, d6: which planes */
        blit_rect(args[A1], args[A1], 12, args[D6] & 0xff);
        break;
    case BLIT_NO_MASK:                  /* from a1's picture to a2's, d6: the logic */
        blit_rect(args[A1], args[A2], args[D6] & 15, 0xff);
        break;
    case BLIT_TEMPLATE:
        blit_template();
        break;
    case BLIT_PATTERN:
        blit_pattern();
        break;
    case BLIT_PLANAR_TO_CHUNKY:
        planar(0);
        break;
    case BLIT_PLANAR_TO_DIRECT:
        planar(1);
        break;
    case CALCULATE_BYTES_PER_ROW:       /* d0: width, d7: format */
        result = (args[D0] & 0xffff) * (args[D7] == RGB_CLUT ? 1 : args[D7] == RGB_R5G6B5PC ? 2 : 4);
        break;
    case CALCULATE_MEMORY:              /* a1: an address, seen as it is */
        result = args[A1];
        break;
    case GET_COMPATIBLE_FORMATS:
        result = RGB_FORMATS;
        break;
    }
    if (function < FUNCTIONS && seen[function] < 6) {
        seen[function]++;
        kprintf("[RTG] %s d0=%08x d1=%08x d7=%08x a1=%08x -> %08x\n", names[function], args[D0], args[D1], args[D7],
                args[A1], result);
    }
}

void h6_rtg_write(uint64_t far, uint64_t value, int size)
{
    uint32_t reg = (uint32_t)far - base;

    if (reg - REG_ARGS < 4 * ARGS) {
        uint32_t n = (reg - REG_ARGS) / 4;
        if (size == 8 && n + 1 < ARGS) {
            args[n] = (uint32_t)(value >> 32);
            args[n + 1] = (uint32_t)value;
        } else {
            args[n] = (uint32_t)value;
        }
    } else if (reg == REG_CALL) {
        call((uint32_t)value & 0xffff);
    }
}

int h6_rtg_active(void)
{
    return show.on && vram && show.width && show.height;
}

/* one line of the card's picture, from p, into the TV's: wide pixels from left on, black beside them */
static void show_line(uint32_t *line, const uint8_t *p, uint32_t width, uint32_t left, uint32_t wide, uint32_t bytes)
{
    typedef uint32_t __attribute__((may_alias)) word_t;
    static uint32_t high[256], low[256];    /* what each byte of a 16 bit pixel gives: both together are its colour */
    uint32_t i = 0, over = 0;               /* i is x * width / wide, without dividing */

    if (!high[255])
        for (uint32_t b = 0; b < 256; b++) {
            uint32_t v = b << 8;
            high[b] = tv_word((v & 0xf800) << 8 | (v & 0xe000) << 3 | (v & 0x0700) << 5 | (v & 0x0600) >> 1);
            low[b] = tv_word((b & 0xe0) << 5 | (b & 0x1f) << 3 | (b & 0x1c) >> 2);
        }
    for (uint32_t x = 0; x < left; x++)
        line[x] = 0;
    for (uint32_t x = left + wide; x < TV_W; x++)
        line[x] = 0;
    line += left;
#define EACH(pixel) for (uint32_t x = 0; x < wide; x++) { \
        line[x] = pixel; \
        for (over += width; over >= wide; over -= wide) \
            i++; \
    }
    if (bytes == 1)
        EACH(show.palette[p[i]])
    else if (bytes == 2)
        EACH(high[p[2 * i + 1]] | low[p[2 * i]])
    else if (!((uintptr_t)p & 3))           /* as the TV has them but for the fourth byte */
        EACH(((const word_t *)p)[i] & tv_word(0xffffff))
    else
        EACH(tv_word(p[4 * i] | p[4 * i + 1] << 8 | (uint32_t)p[4 * i + 2] << 16))
#undef EACH
}

/*
 * The card's whole picture into tv, which is not the one on the screen: in one go, so that what the Amiga moves is caught
 * in as few pictures as can be half at its old place. It fills the TV's height and keeps its shape; a 1280x720 mode goes
 * dot for dot.
 */
void h6_rtg_show(volatile uint32_t *tv)
{
    static union {
        uint64_t two[TV_W / 2];
        uint32_t one[TV_W];
    } line;

    uint32_t width = show.width, height = show.height, start = show.start, pitch = show.pitch, format = show.format;
    int px = sprite.x, py = sprite.y, visible = show.visible;
    if (!vram || !width || !height || width > 4096 || height > 4096)
        return;

    uint32_t wide = width * TV_H / height;
    if (wide > TV_W)
        wide = TV_W;
    uint32_t left = (TV_W - wide) / 2 & ~1u, bytes = format == RGB_CLUT ? 1 : format == RGB_R5G6B5PC ? 2 : 4;
    wide &= ~1u;

    for (uint32_t y = 0, made = ~0u; y < TV_H; y++) {
        uint32_t row_at = y * height / TV_H;
        if (row_at != made) {
            uint64_t from = start + (uint64_t)row_at * pitch;
            if (!visible || !wide || from + (uint64_t)width * bytes > vram_size) {
                for (uint32_t x = 0; x < TV_W; x++)
                    line.one[x] = 0;
            } else {
                show_line(line.one, vram + from, width, left, wide, bytes);
                /* the pointer over it */
                int row_in = (int)row_at - py;
                for (uint32_t x = 0; sprite.on && row_in >= 0 && row_in < (int)sprite.height && x < wide; x++) {
                    int column = (int)(x * width / wide) - px;
                    if (column >= 0 && column < SPRITE_WIDE && sprite.dot[row_in][column])
                        line.one[left + x] = sprite.colour[sprite.dot[row_in][column]];
                }
            }
            made = row_at;
        }

        volatile uint64_t *row = (volatile uint64_t *)(tv + y * TV_W);
        for (uint32_t x = 0; x < TV_W / 2; x++)
            row[x] = line.two[x];
    }
}
