/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Makes a small CD image in memory, for isotest and dirtest: the same folders in ISO 9660's own names, and with
 * DISC_JOLIET or DISC_ROCK in those too. What is in it is in disc_make().
 */
#ifndef DISC_H
#define DISC_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define DISC_SECTORS    120
#define DISC_SIZE       (DISC_SECTORS * 2048u)
#define DISC_BIG        50000u          /* bytes of Tools/Big file.dat */
#define DISC_MANY       60              /* files in Many, more than a sector of records */

enum { DISC_PLAIN, DISC_JOLIET, DISC_ROCK };

static uint8_t disc_byte(uint32_t at) { return (uint8_t)(at * 7 + (at >> 8)); }

static void both32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = p[7 - i] = (uint8_t)(v >> 8 * i);
}

typedef struct { uint8_t *image; uint32_t at, start; int kind; } folder_at_t;

/* a record: name for the kind it is in; use: n bytes of Rock Ridge's */
static void disc_record(folder_at_t *f, const char *name, int raw, uint32_t block, uint32_t size, int flags,
                        const uint8_t *use, uint32_t n)
{
    uint8_t r[256] = { 0 };
    uint32_t named = raw ? 1 : (uint32_t)strlen(name);

    if (raw) {
        r[33] = (uint8_t)(raw - 1);
    } else if (f->kind == DISC_JOLIET) {
        for (uint32_t i = 0; i < named; i++)
            r[34 + 2 * i] = (uint8_t)name[i];
        named *= 2;
    } else {
        memcpy(r + 33, name, named);
    }
    r[32] = (uint8_t)named;
    both32(r + 2, block);
    both32(r + 10, size);
    r[18] = 95, r[19] = 3, r[20] = 1, r[21] = 13, r[22] = 45, r[23] = 30;
    r[25] = (uint8_t)flags;
    uint32_t length = 33 + named + !(named & 1);
    if (n)
        memcpy(r + length, use, n);
    length += n + (n & 1);
    r[0] = (uint8_t)length;
    if (f->at % 2048 + length > 2048)
        f->at = (f->at + 2047) / 2048 * 2048;
    memcpy(f->image + f->at, r, length);
    f->at += length;
}

/* with its Rock Ridge name, and protection bits (-1 none) */
static void disc_rock(folder_at_t *f, const char *name, const char *nm, uint32_t block, uint32_t size, int flags,
                      int protect)
{
    uint8_t use[200] = { 0 };
    uint32_t n = 0, m = (uint32_t)strlen(nm);

    if (protect >= 0) {
        uint8_t as[] = { 'A', 'S', 9, 1, 1, 0, 0, 0, (uint8_t)protect };
        memcpy(use, as, 9);
        n = 9;
    }
    use[n] = 'N', use[n + 1] = 'M', use[n + 2] = (uint8_t)(5 + m), use[n + 3] = 1;
    memcpy(use + n + 5, nm, m);
    disc_record(f, name, 0, block, size, flags, use, n + 5 + m);
}

static folder_at_t disc_folder(uint8_t *image, uint32_t block, uint32_t sectors, uint32_t up, uint32_t up_sectors, int kind,
                               int root)
{
    static const uint8_t sp[] = { 'S', 'P', 7, 1, 0xbe, 0xef, 0 };
    folder_at_t f = { image, block * 2048, block * 2048, kind };

    disc_record(&f, "", 1, block, sectors * 2048, 2, sp, root && kind == DISC_ROCK ? 7 : 0);
    disc_record(&f, "", 2, up, up_sectors * 2048, 2, 0, 0);
    return f;
}

static void disc_descriptor(uint8_t *p, int type, const char *label, uint32_t root)
{
    folder_at_t f = { p, 156, 156, DISC_PLAIN };

    p[0] = (uint8_t)type;
    memcpy(p + 1, "CD001\1", 6);
    memset(p + 40, ' ', 32);
    memcpy(p + 40, label, strlen(label));
    p[129] = p[130] = 0;
    p[128] = 0, p[129] = 8, p[130] = 8;
    disc_record(&f, "", 1, root, 2048, 2, 0, 0);
    memcpy(p + 813, "1995030113453000", 16);
}

/*
 * Read Me.txt (5 bytes), Tools/ with Big file.dat and Deep/x, Many/ with file 0 to 59; with Rock Ridge also a link, a
 * name in two pieces, one that is UTF-8 and one Latin-1, and a folder that lies elsewhere
 */
static void disc_make(uint8_t *image, int kind, const char *label)
{
    memset(image, 0, DISC_SIZE);
    disc_descriptor(image + 16 * 2048, 1, label, 20);
    image[17 * 2048] = 255;
    memcpy(image + 17 * 2048 + 1, "CD001\1", 6);
    if (kind == DISC_JOLIET) {
        disc_descriptor(image + 17 * 2048, 2, "", 40);
        memcpy(image + 17 * 2048 + 88, "%/E", 3);
        image[18 * 2048] = 255;
        memcpy(image + 18 * 2048 + 1, "CD001\1", 6);
    }
    memcpy(image + 60 * 2048, "hello", 5);
    for (uint32_t i = 0; i < DISC_BIG; i++)
        image[61 * 2048 + i] = disc_byte(i);
    image[90 * 2048] = 'x';

    for (int k = 0; k < (kind == DISC_JOLIET ? 2 : 1); k++) {
        uint32_t b = k ? 40 : 20;
        int how = k ? DISC_JOLIET : kind == DISC_ROCK ? DISC_ROCK : DISC_PLAIN;
        folder_at_t root = disc_folder(image, b, 1, b, 1, how, 1), tools = disc_folder(image, b + 1, 1, b, 1, how, 0);
        folder_at_t deep = disc_folder(image, b + 2, 1, b + 1, 1, how, 0), many = disc_folder(image, b + 3, 4, b, 1, how, 0);
        if (how == DISC_ROCK) {
            disc_rock(&root, "READ_ME.TXT;1", "Read Me.txt", 60, 5, 0, 0x40);
            disc_rock(&root, "TOOLS", "Tools", b + 1, 2048, 2, -1);
            disc_rock(&root, "MANY", "Many", b + 3, 4 * 2048, 2, -1);
            disc_rock(&tools, "BIG.DAT;1", "Big file.dat", 61, DISC_BIG, 0, 0);
            disc_rock(&tools, "DEEP", "Deep", b + 2, 2048, 2, -1);
            disc_rock(&deep, "X.;1", "x", 90, 1, 0, -1);
            disc_rock(&root, "CAFE1", "Caf\xe9", 60, 5, 0, -1);
            disc_rock(&root, "CAFE2", "Th\xc3\xa9 \xe2\x82\xac", 60, 5, 0, -1);
            static const uint8_t link[] = { 'N', 'M', 9, 1, 0, 'l', 'i', 'n', 'k', 'S', 'L', 8, 1, 0, 0, 1, 'x' };
            disc_record(&root, "LINK", 0, 60, 0, 0, link, sizeof link);
            uint8_t ce[36] = { 'N', 'M', 8, 1, 1, 't', 'w', 'o', 'C', 'E', 28, 1 };
            both32(ce + 12, 95), both32(ce + 20, 100), both32(ce + 28, 11);
            disc_record(&root, "TWO", 0, 60, 5, 0, ce, sizeof ce);
            memcpy(image + 95 * 2048 + 100, "NM\x0b\1\0 parts", 11);
            /* the folder "far" is in rr_moved, where it is marked RE */
            uint8_t cl[20] = { 'N', 'M', 8, 1, 0, 'f', 'a', 'r', 'C', 'L', 12, 1 };
            both32(cl + 12, 30);
            disc_record(&root, "FAR", 0, 0, 0, 0, cl, sizeof cl);
            folder_at_t moved = disc_folder(image, 31, 1, b, 1, how, 0), far = disc_folder(image, 30, 1, 31, 1, how, 0);
            static const uint8_t re[] = { 'N', 'M', 8, 1, 0, 'f', 'a', 'r', 'R', 'E', 4, 1 };
            disc_record(&moved, "FAR", 0, 30, 2048, 2, re, sizeof re);
            disc_rock(&far, "Y.;1", "y", 90, 1, 0, -1);
            disc_rock(&root, "RR_MOVED", "rr_moved", 31, 2048, 2, -1);
        } else {
            int j = how == DISC_JOLIET;
            disc_record(&root, j ? "Read Me.txt;1" : "READ_ME.TXT;1", 0, 60, 5, 0, 0, 0);
            disc_record(&root, j ? "Tools" : "TOOLS", 0, b + 1, 2048, 2, 0, 0);
            disc_record(&root, j ? "Many" : "MANY", 0, b + 3, 4 * 2048, 2, 0, 0);
            disc_record(&tools, j ? "Big file.dat" : "BIG.DAT;1", 0, 61, DISC_BIG, 0, 0, 0);
            disc_record(&tools, j ? "Deep" : "DEEP", 0, b + 2, 2048, 2, 0, 0);
            disc_record(&deep, j ? "x" : "X.;1", 0, 90, 1, 0, 0, 0);
        }
        for (int i = 0; i < DISC_MANY; i++) {
            char name[40];
            snprintf(name, sizeof name, "FILE_NUMBER_%02d;1", i);
            disc_record(&many, name, 0, 60, 5, 0, 0, 0);
        }
    }
}

#endif
