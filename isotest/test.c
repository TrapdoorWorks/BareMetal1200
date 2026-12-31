/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Test h6/iso_h6.c on a PC, on images disc.h makes, then on the same with bytes changed at random. With a file's name:
 * list a real image and read every file in it. Run by run.sh.
 */

#include <stdlib.h>

#include "disc.h"
#include "iso_h6.h"

static int checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; printf("line %d: %s\n", __LINE__, #x); } } while (0)

static uint8_t *image;
static FILE *real;
static uint64_t image_size;

/* share_h6.c's part: the image is the file */
int32_t share_read(const share_entry_t *file, uint64_t offset, void *data, uint32_t count)
{
    if (offset >= file->size)
        return 0;
    if (count > file->size - offset)
        count = (uint32_t)(file->size - offset);
    if (real)
        return fseeko(real, (off_t)offset, SEEK_SET) || fread(data, 1, count, real) != count ? -1 : (int32_t)count;
    memcpy(data, image + offset, count);
    return (int32_t)count;
}

void share_settle(share_entry_t *file) { file->contiguous = 1; }

static int open_image(void)
{
    share_entry_t file = { .size = image_size, .cluster = 5 };
    return h6_iso_open(&file);
}

static int find(const char *path, share_entry_t *e)
{
    share_entry_t root;
    h6_iso_root(&root);
    return h6_iso_lookup(&root, path, e);
}

static int count(const char *path)
{
    share_entry_t dir, e;
    share_dir_t at;
    int n = 0, r;

    if (find(path, &dir) != 1 || h6_iso_dir_open(&dir, &at))
        return -1;
    while ((r = h6_iso_dir_next(&at, &e)) == 1)
        CHECK(at.seen == (uint32_t)++n);
    CHECK(h6_iso_dir_next(&at, &e) == r);
    return r ? -1 : n;
}

static void good(int kind)
{
    static uint8_t data[DISC_BIG + 10];
    share_entry_t e;
    int plain = kind == DISC_PLAIN;

    disc_make(image, kind, "My Disc");
    CHECK(!open_image() && !strcmp(h6_iso_label(), "My Disc"));
    h6_iso_root(&e);
    CHECK(e.directory && e.days == 17 * 365 + 4 + 59 && e.mins == 13 * 60 + 45 && e.ticks == 1500);
    CHECK(count("") == (kind == DISC_ROCK ? 8 : 3));
    CHECK(find(plain ? "read_me.txt" : "read me.TXT", &e) == 1 && !e.directory && e.size == 5);
    CHECK(!strcmp(e.name, plain ? "READ_ME.TXT" : "Read Me.txt") && e.attr == (kind == DISC_ROCK ? 0x40 : 0));
    CHECK(e.days == 17 * 365 + 4 + 59 && e.mins == 13 * 60 + 45 && e.ticks == 1500);
    CHECK(h6_iso_read(&e, 0, data, 100) == 5 && !memcmp(data, "hello", 5));
    CHECK(h6_iso_read(&e, 5, data, 100) == 0 && h6_iso_read(&e, 3, data, 1) == 1 && data[0] == 'l');
    CHECK(find(plain ? "tools/big.dat" : "Tools/Big file.dat", &e) == 1 && e.size == DISC_BIG);
    CHECK(h6_iso_read(&e, 1001, data, sizeof data) == DISC_BIG - 1001);
    int same = 1;
    for (uint32_t i = 1001; i < DISC_BIG; i++)
        same &= data[i - 1001] == disc_byte(i);
    CHECK(same);
    CHECK(find("/Tools//deep/X", &e) == 1 && e.size == 1 && find("tools/deep/x/y", &e) == 0);
    CHECK(find("tool", &e) == 0 && find("toolss", &e) == 0 && find("..", &e) == 0);
    CHECK(count("many") == DISC_MANY && find("many/file_number_59", &e) == 1);
    CHECK(find("tools", &e) == 1 && e.directory && !e.size && h6_iso_read(&e, 0, data, 1) == -1);
    if (kind == DISC_ROCK) {
        CHECK(find("Caf\xe9", &e) == 1 && find("th\xe9 ?", &e) == 1 && find("two parts", &e) == 1 && e.size == 5);
        CHECK(find("link", &e) == 0 && count("rr_moved") == 0);
        CHECK(find("far", &e) == 1 && e.directory && find("far/y", &e) == 1 && e.size == 1);
    }
    h6_iso_close();
    CHECK(find("tools", &e) == -1);
}

/* everything in a folder and below it, as far as it goes */
static uint32_t walked, bytes, folders;
static void walk(const share_entry_t *dir, int depth, int say)
{
    static uint8_t data[65536];
    share_entry_t e;
    share_dir_t at;
    int r;

    if (h6_iso_dir_open(dir, &at))
        return;
    while ((r = h6_iso_dir_next(&at, &e)) == 1 && (say || walked < 3000)) {
        walked++;
        CHECK(strlen(e.name) && strlen(e.name) <= SHARE_NAME_MAX);
        if (say && depth < 2)
            printf("%*s%s%s  %u\n", depth * 2, "", e.name, e.directory ? "/" : "", (unsigned)e.size);
        if (e.directory) {
            folders++;
            if (depth < 20)
                walk(&e, depth + 1, say);
        } else {
            int32_t got = 0;
            for (uint64_t from = 0; from < e.size && (say || !from); from += (uint32_t)got) {
                got = h6_iso_read(&e, from, data, sizeof data);
                if (got <= 0)
                    break;
                bytes += (uint32_t)got;
            }
            if (say)
                CHECK(got >= 0);
        }
    }
    if (say)
        CHECK(!r);
}

int main(int argc, char **argv)
{
    share_entry_t root;

    if (argc > 1) {
        real = fopen(argv[1], "rb");
        if (!real || fseeko(real, 0, SEEK_END))
            return 2;
        image_size = (uint64_t)ftello(real);
        CHECK(!open_image());
        printf("\"%s\"\n", h6_iso_label());
        h6_iso_root(&root);
        walk(&root, 0, 1);
        printf("%u names, %u folders, %u bytes read; %d failed\n", walked, folders, bytes, failures);
        return failures != 0;
    }
    image = malloc(DISC_SIZE);          /* exactly, so that a step past it is caught */
    image_size = DISC_SIZE;
    for (int kind = 0; kind < 3; kind++)
        good(kind);

    memset(image, 0, DISC_SIZE);
    CHECK(open_image() == -1);
    disc_make(image, DISC_PLAIN, "");
    CHECK(!open_image() && !h6_iso_label()[0]);
    image_size = 16 * 2048 + 100;       /* cut off */
    CHECK(open_image() == -1);
    image_size = 62 * 2048;
    CHECK(!open_image());
    share_entry_t e;
    uint8_t data[8000];
    CHECK(find("tools/big.dat", &e) == 1 && h6_iso_read(&e, 0, data, 2000) == 2000);
    CHECK(h6_iso_read(&e, 0, data, 8000) == -1);
    image_size = DISC_SIZE;
    disc_make(image, DISC_PLAIN, "");
    image[20 * 2048 + 34 + 34] = 20;    /* a record too short to be one */
    CHECK(!open_image() && count("") == -1 && find("tools", &e) == -1);

    srand(1);
    for (int round = 0; round < 30000; round++) {
        if (!(round % 10))
            disc_make(image, round / 10 % 3, "Disc");
        for (int i = 0; i < 6; i++) {
            uint32_t s = i ? 20u + (uint32_t)rand() % 25 : 16u + (uint32_t)rand() % 2;
            image[s * 2048 + (uint32_t)rand() % (i & 1 ? 500 : 2048)] = (uint8_t)rand();
        }
        if (open_image())
            continue;
        h6_iso_root(&root);
        walked = 0;
        walk(&root, 0, 0);
    }
    printf("isotest: %d checks, %d failed; %u folders and %u bytes in damaged images\n", checks, failures, folders, bytes);
    return failures != 0;
}
