/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The A1200's hard drive, as Kickstart's scsi.device sees it: Gayle's identity and interrupt registers, and behind them
 * one ATA drive. The drive is an image in memory, where what is written lasts until the power goes, or sectors that
 * something else reads and writes (stick_h6.c). Nothing here touches the H6, so the file also builds on a PC (idetest/).
 *
 * The addresses:
 *   0xDA0000-0xDA3FFF  the drive's registers, one every four bytes; bit 12 picks the control block
 *   0xDA8000 status    0xDA9000 interrupt change    0xDAA000 interrupt enable    0xDAB000 configuration
 *   0xDE1000           Gayle's identity, read one bit at a time
 */

#include <stdint.h>

#include "ide_h6.h"

#define SECTOR          512
#define MOST_MULTIPLE   16
#define GAYLE_ID        0xd1            /* an A1200's */
#define IRQ_IDE         0x80

#define ERR             0x01
#define DRQ             0x08
#define READY           0x50            /* drive ready, seek complete */
#define ABRT            0x04
#define IDNF            0x10

enum { NOTHING, TO_HOST, FROM_HOST };

static struct {
    uint8_t *image;
    uint32_t sectors;
    /* a dynamic VHD: its table of blocks, and where the next new block goes */
    uint8_t *bat;
    uint32_t block, bitmap, used, room;
    int (*rw)(uint32_t lba, uint32_t count, uint8_t *data, int write);
} disk;

static struct {
    uint8_t error, feature, nsect, sector, lcyl, hcyl, select, status, control;
    uint8_t buffer[MOST_MULTIPLE * SECTOR];
    uint32_t at, length;                /* the data port's place in the buffer */
    uint32_t lba, left;                 /* of the running command */
    uint8_t phase, multiple, per_block, irq;
    uint32_t heads, spt;                /* the translation in force */
} ata;

static struct {
    uint8_t change, enable, config, id_bit;
} gayle;

static uint64_t be(const uint8_t *p, int n)
{
    uint64_t v = 0;
    while (n--)
        v = v << 8 | *p++;
    return v;
}

static int same(const uint8_t *p, const char *text)
{
    while (*text)
        if (*p++ != (uint8_t)*text++)
            return 0;
    return 1;
}

static void fill(uint8_t *p, uint8_t v, uint32_t n)
{
    while (n--)
        *p++ = v;
}

static void copy(uint8_t *to, const uint8_t *from, uint32_t n)
{
    while (n--)
        *to++ = *from++;
}

/* where a sector is in the image; 0 if it has no place (yet) */
static uint8_t *place(uint32_t lba, int make)
{
    if (!disk.bat)
        return disk.image + (uint64_t)lba * SECTOR;

    uint32_t per = disk.block / SECTOR;
    uint8_t *entry = disk.bat + 4 * (lba / per);
    uint32_t at = be(entry, 4);
    if (at == 0xffffffff) {
        uint32_t need = disk.bitmap + disk.block;
        if (!make || need > disk.room - disk.used)
            return 0;
        at = disk.used / SECTOR;
        fill(disk.image + disk.used, 0xff, disk.bitmap);
        fill(disk.image + disk.used + disk.bitmap, 0, disk.block);
        disk.used += need;
        for (int i = 0; i < 4; i++)
            entry[i] = at >> (24 - 8 * i);
    } else if ((uint64_t)at * SECTOR + disk.bitmap + disk.block > disk.room) {
        return 0;                       /* the table points outside the image */
    }
    return disk.image + (uint64_t)at * SECTOR + disk.bitmap + (lba % per) * SECTOR;
}

/* sectors of the drive, from or to where it is: 0, or -1 */
static int sectors_move(uint32_t lba, uint32_t count, uint8_t *data, int write)
{
    if (disk.rw)
        return disk.rw(lba, count, data, write);

    for (uint32_t i = 0; i < count; i++, data += SECTOR) {
        uint8_t *at = place(lba + i, write);
        if (write) {
            if (!at)
                return -1;              /* no room left for the image to grow */
            copy(at, data, SECTOR);
        } else if (at) {
            copy(data, at, SECTOR);
        } else {
            fill(data, 0, SECTOR);
        }
    }
    return 0;
}

static int attach_vhd(uint8_t *image, uint32_t size, uint32_t room)
{
    uint64_t length = be(image + 48, 8);
    if (be(image + 60, 4) != 3 || size < 1536)
        return -1;                      /* only the sparse kind starts with its footer */
    uint64_t header = be(image + 16, 8);
    if (header > size - 1024 || !same(image + header, "cxsparse"))
        return -1;
    uint64_t bat = be(image + header + 16, 8);
    uint32_t entries = be(image + header + 28, 4);
    uint32_t block = be(image + header + 32, 4);
    if (!block || block % SECTOR || block > 1u << 28 || bat > size || 4ULL * entries > size - bat ||
        (uint64_t)entries * block < length)
        return -1;

    disk.image = image;
    disk.bat = image + bat;
    disk.block = block;
    disk.bitmap = (block / SECTOR / 8 + SECTOR - 1) / SECTOR * SECTOR;
    disk.used = (size + SECTOR - 1) / SECTOR * SECTOR;
    disk.room = room;
    disk.sectors = length / SECTOR;
    return 0;
}

static void reset_drive(void)
{
    ata.error = 1;                      /* passed its own test */
    ata.nsect = ata.sector = 1;
    ata.lcyl = ata.hcyl = ata.select = 0;
    ata.status = READY;
    ata.phase = NOTHING;
    ata.irq = 0;
}

static void start_port(void)
{
    ata.heads = 16;
    ata.spt = 63;
    ata.multiple = 0;
    ata.control = 0;
    gayle.change = gayle.enable = gayle.config = gayle.id_bit = 0;
    reset_drive();
}

void h6_ide_reset(void)
{
    start_port();
}

void h6_ide_attach_disk(uint32_t sectors, int (*rw)(uint32_t lba, uint32_t count, uint8_t *data, int write))
{
    disk.bat = 0;
    disk.rw = rw;
    disk.sectors = sectors;
    start_port();
}

int h6_ide_attach(uint8_t *image, uint32_t size, uint32_t room)
{
    disk.sectors = 0;
    disk.bat = 0;
    disk.rw = 0;
    if (size >= 512 && room >= size && same(image, "conectix")) {
        if (attach_vhd(image, size, room))
            return -1;
    } else {
        /* a rigid disk block is in one of the first 16 sectors */
        int found = 0;
        for (uint32_t i = 0; i < 16 && (i + 1) * SECTOR <= size; i++)
            found |= same(image + i * SECTOR, "RDSK");
        if (!found)
            return -1;
        disk.image = image;
        disk.sectors = size / SECTOR;
    }
    start_port();
    return 0;
}

static void interrupt(void)
{
    if (ata.control & 2)                /* told not to */
        return;
    ata.irq = 1;
    gayle.change |= IRQ_IDE;
}

static void fail(uint8_t why)
{
    ata.error = why;
    ata.status = READY | ERR;
    ata.phase = NOTHING;
    interrupt();
}

/* IDENTIFY's words are stored low byte first, as they are on the drive */
static void word(int n, uint16_t v)
{
    ata.buffer[2 * n] = v;
    ata.buffer[2 * n + 1] = v >> 8;
}

/* its strings have the first character of each pair in the high byte */
static void string(int n, int words, const char *text)
{
    for (int i = 0; i < words; i++) {
        char a = *text ? *text++ : ' ';
        char b = *text ? *text++ : ' ';
        word(n + i, (uint16_t)((uint8_t)a << 8 | (uint8_t)b));
    }
}

static void identify(void)
{
    uint32_t cylinders = disk.sectors / (16 * 63);
    uint32_t chs = cylinders * 16 * 63;

    fill(ata.buffer, 0, SECTOR);
    word(0, 0x0040);
    word(1, cylinders);
    word(3, 16);
    word(6, 63);
    string(10, 10, "BM1200-0001");
    string(23, 4, "1.0");
    string(27, 20, "BareMetal1200 memory drive");
    word(47, 0x8000 | MOST_MULTIPLE);
    word(49, 0x0200);                   /* LBA */
    word(53, 1);
    word(54, disk.sectors / (ata.heads * ata.spt));
    word(55, ata.heads);
    word(56, ata.spt);
    word(57, chs);
    word(58, chs >> 16);
    word(60, disk.sectors);
    word(61, disk.sectors >> 16);
}

/* the sector the registers name */
static uint32_t address(void)
{
    if (ata.select & 0x40)
        return (uint32_t)(ata.select & 15) << 24 | ata.hcyl << 16 | ata.lcyl << 8 | ata.sector;
    return ((ata.hcyl << 8 | ata.lcyl) * ata.heads + (ata.select & 15)) * ata.spt + ata.sector - 1;
}

/* the next part of a read, into the buffer */
static void read_block(void)
{
    uint32_t n = ata.left < ata.per_block ? ata.left : ata.per_block;

    if (sectors_move(ata.lba, n, ata.buffer, 0)) {
        fail(ABRT);
        return;
    }
    ata.lba += n;
    ata.left -= n;
    ata.at = 0;
    ata.length = n * SECTOR;
    ata.phase = TO_HOST;
    ata.status = READY | DRQ;
    interrupt();
}

/* room for the next part of a write */
static void expect_block(void)
{
    uint32_t n = ata.left < ata.per_block ? ata.left : ata.per_block;

    ata.at = 0;
    ata.length = n * SECTOR;
    ata.phase = FROM_HOST;
    ata.status = READY | DRQ;
}

static void block_written(void)
{
    uint32_t n = ata.length / SECTOR;

    if (sectors_move(ata.lba, n, ata.buffer, 1)) {
        fail(ABRT);
        return;
    }
    ata.lba += n;
    ata.left -= n;
    if (ata.left)
        expect_block();
    else {
        ata.phase = NOTHING;
        ata.status = READY;
    }
    interrupt();
}

static void transfer(int to_host, int per_block)
{
    ata.lba = address();
    ata.left = ata.nsect ? ata.nsect : 256;
    ata.per_block = per_block;
    if (!per_block) {
        fail(ABRT);
        return;
    }
    if (ata.lba >= disk.sectors || ata.left > disk.sectors - ata.lba) {
        fail(IDNF);
        return;
    }
    if (to_host)
        read_block();
    else
        expect_block();                 /* no interrupt before the first part */
}

static void command(uint8_t c)
{
    if (ata.select & 0x10)              /* there is no second drive */
        return;

    ata.irq = 0;
    ata.error = 0;
    ata.status = READY;
    ata.phase = NOTHING;

    switch (c) {
    case 0x20: case 0x21:               /* read */
        transfer(1, 1);
        break;
    case 0x30: case 0x31:               /* write */
        transfer(0, 1);
        break;
    case 0xc4:                          /* read multiple */
        transfer(1, ata.multiple);
        break;
    case 0xc5:                          /* write multiple */
        transfer(0, ata.multiple);
        break;
    case 0xc6:                          /* set multiple */
        if (ata.nsect > MOST_MULTIPLE) {
            fail(ABRT);
            break;
        }
        ata.multiple = ata.nsect;
        interrupt();
        break;
    case 0xec:                          /* identify */
        identify();
        ata.at = 0;
        ata.length = SECTOR;
        ata.left = 0;
        ata.phase = TO_HOST;
        ata.status = READY | DRQ;
        interrupt();
        break;
    case 0x91:                          /* initialize device parameters */
        if (!ata.nsect) {
            fail(ABRT);
            break;
        }
        ata.heads = (ata.select & 15) + 1;
        ata.spt = ata.nsect;
        interrupt();
        break;
    case 0x90:                          /* diagnostic */
        reset_drive();
        interrupt();
        break;
    case 0xe5:                          /* check power mode: awake */
        ata.nsect = 0xff;
        interrupt();
        break;
    case 0x40: case 0x41:               /* verify */
    case 0x70:                          /* seek */
    case 0xe0: case 0xe1: case 0xe2: case 0xe3: case 0xe6:      /* idle, standby, sleep */
    case 0xe7:                          /* flush cache */
    case 0xef:                          /* set features */
        interrupt();
        break;
    default:
        if ((c & 0xf0) == 0x10) {       /* recalibrate */
            interrupt();
            break;
        }
        fail(ABRT);
    }
}

static uint16_t data_read(void)
{
    if (ata.phase != TO_HOST || (ata.select & 0x10))
        return 0xffff;

    uint16_t v = ata.buffer[ata.at] << 8 | ata.buffer[ata.at + 1];
    ata.at += 2;
    if (ata.at >= ata.length) {
        if (ata.left)
            read_block();
        else {
            ata.phase = NOTHING;
            ata.status = READY;
        }
    }
    return v;
}

static void data_write(uint16_t v)
{
    if (ata.phase != FROM_HOST || (ata.select & 0x10))
        return;

    ata.buffer[ata.at] = v >> 8;
    ata.buffer[ata.at + 1] = v;
    ata.at += 2;
    if (ata.at >= ata.length)
        block_written();
}

static uint8_t register_read(uint32_t addr)
{
    int absent = ata.select & 0x10;
    int reg = (addr >> 2) & 7;

    if (addr & 0x1000)                  /* control block: the status again, without taking the interrupt */
        return reg == 6 ? (absent ? 0 : ata.status) : 0xff;

    switch (reg) {
    case 1: return ata.error;
    case 2: return ata.nsect;
    case 3: return ata.sector;
    case 4: return ata.lcyl;
    case 5: return ata.hcyl;
    case 6: return ata.select;
    case 7:
        if (absent)
            return 0;
        ata.irq = 0;
        return ata.status;
    }
    return 0xff;
}

static void register_write(uint32_t addr, uint8_t v)
{
    int reg = (addr >> 2) & 7;

    if (addr & 0x1000) {
        if (reg == 6) {
            if ((ata.control & 4) && !(v & 4))
                reset_drive();
            ata.control = v;
        }
        return;
    }
    switch (reg) {
    case 1: ata.feature = v; break;
    case 2: ata.nsect = v; break;
    case 3: ata.sector = v; break;
    case 4: ata.lcyl = v; break;
    case 5: ata.hcyl = v; break;
    case 6: ata.select = v; break;
    case 7: command(v); break;
    }
}

static int is_data(uint32_t addr)
{
    return addr < 0xda4000 && !(addr & 0x1000) && !((addr >> 2) & 7);
}

int h6_ide_address(uint64_t far)
{
    return disk.sectors && ((far >= 0xda0000 && far < 0xdac000) || (far >= 0xde1000 && far < 0xde2000));
}

uint64_t h6_ide_read(uint32_t addr, int size)
{
    uint8_t v;

    if (is_data(addr) && size > 1) {
        uint64_t data = 0;
        for (int i = 0; i < size; i += 2)
            data = data << 16 | data_read();
        return data;
    }

    if (addr >= 0xde0000)
        v = (GAYLE_ID << (gayle.id_bit < 8 ? gayle.id_bit++ : 8)) & 0x80;
    else if (addr < 0xda4000)
        v = register_read(addr);
    else
        switch (addr >> 12) {
        case 0xda8: v = ata.irq ? IRQ_IDE : 0; break;
        case 0xda9: v = gayle.change; break;
        case 0xdaa: v = gayle.enable; break;
        case 0xdab: v = gayle.config; break;
        default: v = 0; break;
        }

    /* a register answers on every byte of a wider read */
    return v * 0x0101010101010101ULL >> (64 - 8 * size);
}

void h6_ide_write(uint32_t addr, uint64_t value, int size)
{
    if (is_data(addr) && size > 1) {
        for (int i = size - 2; i >= 0; i -= 2)
            data_write(value >> (8 * i));
        return;
    }

    uint8_t v = value >> (8 * (size - 1));      /* the byte at the address */

    if (addr >= 0xde0000)
        gayle.id_bit = 0;
    else if (addr < 0xda4000)
        register_write(addr, v);
    else
        switch (addr >> 12) {
        case 0xda9: gayle.change &= v; break;   /* a 0 clears */
        case 0xdaa: gayle.enable = v; break;
        case 0xdab: gayle.config = v; break;
        }
}

int h6_ide_irq(void)
{
    return disk.sectors && (gayle.change & gayle.enable & IRQ_IDE);
}
