/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Paula's sound over HDMI on the H6, at 48 kHz: the chip core's samples go into a ring in memory, a DMA channel goes round
 * the ring for ever into I2S1, and I2S1 feeds the HDMI controller. The boot loader starts HDMI as DVI, which carries no
 * sound, so the controller is switched over here. Register setup follows Linux 6.12 (sound/soc/sunxi/sun4i-i2s.c,
 * drivers/dma/sun6i-dma.c, drivers/clk/sunxi-ng/ccu-sun50i-h6.c, drivers/gpu/drm/bridge/synopsys/dw-hdmi.c).
 */

#include <stdint.h>

#include "aga/chipset.h"
#include "audio_h6.h"
#include "support.h"

#define CCU             0x03001000UL
#define DMA             0x03002000UL
#define DMA_CH          (DMA + 0x100)       /* channel 0, the only one in use */
#define I2S             0x05091000UL        /* I2S1: wired to the HDMI block inside the chip */
#define HDMI            0x06000000UL

#define RATE            48000
#define FRAMES          8192                /* the ring: a stereo pair of 16-bit samples each, 170 ms */
#define TARGET          1536                /* what is kept ahead of the DMA after it ran short: 32 ms */
#define MOST            3072                /* more than this waiting is sound falling behind: new samples are dropped */
#define LEAST           256
#define CHIME           (RATE / 4)

static volatile uint16_t *ring;             /* uncached; little-endian, as the DMA reads it */
static uintptr_t ring_at;
static uint32_t wr, rd;                     /* frames: next to be written, next the DMA will take */
static uint32_t chime;

static inline uint16_t le16(int16_t v)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap16((uint16_t)v);
#else
    return (uint16_t)v;
#endif
}

static inline void hdmi_write(uint32_t reg, uint8_t v)
{
    *(volatile uint8_t *)(HDMI + reg) = v;
    __asm__ volatile("dsb sy");
}

static inline uint8_t hdmi_read(uint32_t reg)
{
    uint8_t v = *(volatile uint8_t *)(HDMI + reg);
    __asm__ volatile("dsb sy");
    return v;
}

static void set(uintptr_t reg, uint32_t bits)
{
    wr32le(reg, rd32le(reg) | bits);
}

static void wait_us(uint32_t us)
{
    uint64_t hz, start, now;

    __asm__ volatile("mrs %0, CNTFRQ_EL0; isb; mrs %1, CNTVCT_EL0" : "=r"(hz), "=r"(start));
    do
        __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(now));
    while (now - start < hz / 1000000 * us);
}

/* PLL_AUDIO at 589.824 MHz (with its sigma-delta fraction), which gives I2S1 24.576 MHz = 512 * 48 kHz */
static int clocks(void)
{
    wr32le(CCU + 0x178, 0xc00126e9);
    wr32le(CCU + 0x078, (1u << 31) | (1u << 29) | (1u << 24) | (11u << 16) | (23u << 8) | 1u);
    for (int i = 0; !(rd32le(CCU + 0x078) & (1u << 28)); i++) {
        if (i == 1000)
            return 0;
        wait_us(10);
    }
    wr32le(CCU + 0xa14, 1u << 31);                  /* I2S1's clock: pll-audio, not divided */
    set(CCU + 0xa1c, (1u << 17) | (1u << 1));       /* I2S1's reset and bus gate */
    set(CCU + 0x804, 1u << 0);                      /* DMA's way to memory */
    set(CCU + 0x70c, (1u << 16) | (1u << 0));       /* DMA's reset and bus gate */
    wait_us(10);
    return 1;
}

/* I2S, two 32-bit slots, 16-bit samples, I2S1 making the clocks: BCLK 3.072 MHz, MCLK 6.144 MHz */
static void i2s_start(void)
{
    wr32le(I2S + 0x00, (1u << 18) | (1u << 17) | (1u << 4));     /* drive BCLK and LRCK; I2S mode */
    wr32le(I2S + 0x04, (31u << 8) | (3u << 4) | 7u);             /* LRCK period, sample and slot width */
    wr32le(I2S + 0x08, 0);                                      /* as Linux leaves it */
    wr32le(I2S + 0x24, (1u << 8) | (5u << 4) | 3u);              /* MCLK on, BCLK /8, MCLK /4 */
    wr32le(I2S + 0x30, 0x11);                                    /* two slots */
    wr32le(I2S + 0x34, (1u << 20) | (1u << 16) | 3u);            /* one bit late, two channels, both on */
    wr32le(I2S + 0x44, 0xfedcba98);
    wr32le(I2S + 0x48, 0x76543210);
    wr32le(I2S + 0x14, 0x000400f4);                              /* 16-bit samples in the FIFO's low half */
    set(I2S + 0x14, 1u << 25);                                   /* empty the FIFO */
    wr32le(I2S + 0x28, 0);
    set(I2S + 0x00, (1u << 8) | (1u << 2) | (1u << 0));          /* data out, transmitter, all of it */
    set(I2S + 0x1c, 1u << 7);                                    /* ask the DMA for data */
}

static void dma_start(uintptr_t list)
{
    volatile uint32_t *lli = (volatile uint32_t *)list;

    wr32le(DMA + 0x28, 4);                  /* no automatic clock gating, as Linux sets it */
    wr32le((uintptr_t)&lli[0], 0x03440241); /* from memory to I2S1 (request 4), 16 bits at a time, bursts of 4 */
    wr32le((uintptr_t)&lli[1], (uint32_t)ring_at);
    wr32le((uintptr_t)&lli[2], (uint32_t)(I2S + 0x20));
    wr32le((uintptr_t)&lli[3], FRAMES * 4);
    wr32le((uintptr_t)&lli[4], 8);
    wr32le((uintptr_t)&lli[5], (uint32_t)list);                  /* and again from the start */
    __asm__ volatile("dsb sy");
    wr32le(DMA_CH + 0x08, (uint32_t)list);
    wr32le(DMA_CH + 0x00, 1);
}

/* the controller from DVI to HDMI, and its audio: 48 kHz stereo from I2S, N = 6144, CTS worked out by the hardware */
static void hdmi_start(void)
{
    hdmi_write(0x1000, hdmi_read(0x1000) | 0x08);           /* FC_INVIDCONF: HDMI signalling */

    hdmi_write(0x3100, 0x80);                               /* AUD_CONF0: empty the audio FIFOs */
    hdmi_write(0x4002, (uint8_t)~0x08);                     /* MC_SWRSTZ: reset the I2S part */

    hdmi_write(0x1063, hdmi_read(0x1063) & ~0x01);          /* FC_AUDSCONF: two channels */
    hdmi_write(0x1025, 1 << 4);                             /* FC_AUDICONF0: the infoframe says two */
    hdmi_write(0x1027, 0);                                  /* FC_AUDICONF2: front left and right */
    hdmi_write(0x106e, 0x02);                               /* channel status: 48 kHz */
    hdmi_write(0x106f, 0x02);                               /* channel status: 16 bits */

    hdmi_write(0x3205, 0);                                  /* CTS: automatic */
    hdmi_write(0x3204, 0);
    hdmi_write(0x3203, 0);
    hdmi_write(0x3202, 0);                                  /* N = 6144 */
    hdmi_write(0x3201, 0x18);
    hdmi_write(0x3200, 0);

    hdmi_write(0x3206, 4);                                  /* AUD_INPUTCLKFS: 64 bit clocks a sample pair */
    hdmi_write(0x3100, 0x21);                               /* AUD_CONF0: I2S, first lane */
    hdmi_write(0x3101, 0x10);                               /* AUD_CONF1: 16 bits, standard I2S */

    hdmi_write(0x4001, hdmi_read(0x4001) & ~0x08);          /* MC_CLKDIS: the audio clock runs */

    /* the picture's information packet: RGB, 16:9, 1280x720 at 60 Hz (VIC 4) */
    hdmi_write(0x1019, 0x60);
    hdmi_write(0x101a, 0x28);
    hdmi_write(0x101b, 0x04);
    hdmi_write(0x101c, 0x04);

    /* a change to the frame composer counts after a reset of the TMDS side and another write (dw-hdmi.c) */
    hdmi_write(0x4002, (uint8_t)~0x02);
    uint8_t invidconf = hdmi_read(0x1000);
    for (int i = 0; i < 4; i++)
        hdmi_write(0x1000, invidconf);
}

/*
 * memory: 64 KB, uncached, at the same address for us and for the DMA. The caller has mapped the registers and knows
 * that the boot loader started HDMI.
 */
void h6_audio_init(uintptr_t memory)
{
    if (!clocks()) {
        kprintf("[H6] no sound: the audio clock did not lock\n");
        return;
    }
    ring_at = memory;
    for (uint32_t i = 0; i < FRAMES * 2; i++)
        ((volatile uint16_t *)memory)[i] = 0;
    ring = (volatile uint16_t *)memory;
    wr = TARGET;
    chime = 0;

    i2s_start();
    dma_start(memory + FRAMES * 4);
    hdmi_start();
    kprintf("[H6] sound over HDMI\n");
}

static int stereo = 100;

/* drive sounds, mixed into what the Amiga plays: a knock for each step of a floppy head, a short tick for the disk */
#define KNOCK   288                         /* samples: 6 ms */
#define SNAP    40                          /* of noise at its start */
#define PITCH   2360                        /* of the ring after it, 1.1 kHz: 2 pi f / RATE in 1/16384 */
#define APART   1440                        /* from one knock to the next, 30 ms: steps may come far faster */
#define TICK    240                         /* 5 ms */
#define BACKLOG 14                          /* clicks still owed at most: about a quarter of a second */
static int floppy_sound, disk_sound;
static volatile uint32_t steps, ticks;      /* counted by whoever moves, heard by the chips' loop */
static volatile uint64_t heard_at[H6_HEARD];    /* for the Machine page */

static uint64_t now_counter(uint64_t *hz)
{
    uint64_t now;

    asm volatile("mrs %0, cntpct_el0; mrs %1, cntfrq_el0" : "=r"(now), "=r"(*hz));
    return now;
}

static void mark(int what)
{
    uint64_t hz;

    heard_at[what] = now_counter(&hz);
}

int h6_audio_ago(int what)
{
    uint64_t hz, now = now_counter(&hz);

    return heard_at[what] ? (int)((now - heard_at[what]) / hz) : -1;
}

void h6_audio_sounds(int floppy, int hard)
{
    floppy_sound = floppy;
    disk_sound = hard;
}

void h6_audio_step(void) { steps++; mark(H6_HEARD_STEP); }
void h6_audio_disk(void) { ticks++; mark(H6_HEARD_DISK); }

static int drive_noise(void)
{
    static uint32_t heard_steps, heard_ticks, noise = 0x1d872b41;
    static int knock, tick, rest, wait, ring_s, ring_c;
    int sum = 0;

    if (wait)
        wait--;
    if (steps != heard_steps && !wait) {    /* a fast run of steps is a chatter, not a buzz */
        wait = APART;
        heard_steps = steps;
        if (floppy_sound)
            knock = KNOCK;                  /* floppy_sound and disk_sound are volumes, 0 to 100 */
        if (floppy_sound) {
            ring_s = 0;
            ring_c = floppy_sound * 90;
        }
    }
    if (rest)
        rest--;
    if (ticks - heard_ticks > BACKLOG)
        heard_ticks = ticks - BACKLOG;
    if (ticks != heard_ticks && !rest) {    /* one at a time, unevenly, as a head seeks about */
        heard_ticks++;
        if (disk_sound) {
            tick = TICK;
            rest = 500 + noise % 1000;      /* 10 to 31 ms */
        }
    }
    noise ^= noise << 13;
    noise ^= noise >> 17;
    noise ^= noise << 5;
    if (knock) {                            /* a tock: a snap of noise and a short high ring, no low note */
        ring_s += ring_c * PITCH / 16384;
        ring_c -= ring_s * PITCH / 16384;
        ring_s -= ring_s / 48;
        ring_c -= ring_c / 48;
        sum += ring_s;
        if (knock > KNOCK - SNAP) {
            int level = (knock - (KNOCK - SNAP)) * floppy_sound * 110 / SNAP;
            sum += (int)(noise % (uint32_t)(2 * level + 1)) - level;
        }
        knock--;
    }
    if (tick) {
        int level = tick * disk_sound * 100 / TICK;
        sum += (int)(noise % (uint32_t)(2 * level + 1)) - level;
        tick--;
    }
    return sum;
}

static int16_t clip(int v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

void h6_audio_stereo(int separation)
{
    stereo = separation;
}

static void put(uint32_t at, int16_t left, int16_t right)
{
    at &= FRAMES - 1;
    ring[at * 2] = le16(left);
    ring[at * 2 + 1] = le16(right);
}

/* two short notes as the machine starts: the way to the TV works, whatever the Amiga then does */
static int16_t chime_sample(uint32_t i)
{
    uint32_t period = i < CHIME / 2 ? RATE / 660 : RATE / 880;

    return (i % period) < period / 2 ? 3000 : -3000;
}

/* often enough that the ring never runs dry: every turn of the chips' loop */
void h6_audio_poll(aga_t *aga)
{
    static int16_t chunk[256 * 2];

    if (!ring)
        return;

    uint32_t now = ((rd32le(DMA_CH + 0x10) - (uint32_t)ring_at) / 4) & (FRAMES - 1);

    uint32_t step = (now - rd) & (FRAMES - 1);
    if (step > FRAMES / 2) {
        /* 85 ms or more at once: not a position the DMA can have reached. It reads wrong now and then (some three
           times a second, seen on the machine); believing it silenced the whole ring, heard as stutter */
        now = rd & (FRAMES - 1);
        /* not marked: this one is ignored, and nothing is heard of it */
    }

    /* what has been played is silenced, so that a stall is heard as silence and not as the same sound over again */
    while ((rd & (FRAMES - 1)) != now) {
        put(rd, 0, 0);
        rd++;
    }
    if ((int32_t)(wr - rd) < LEAST) {
        wr = rd + TARGET;
        mark(H6_HEARD_GAP);                 /* the ring ran dry: a hole in what is heard */
    }

    for (;;) {
        int got = aga_audio_pull(aga, chunk, 256, RATE);

        for (int i = 0; i < got; i++) {
            if (wr - rd >= MOST)
                break;                  /* dropped */
            int16_t left = chunk[2 * i], right = chunk[2 * i + 1];
            if (chime < CHIME) {
                left = right = chime_sample(chime);
                chime++;
            }
            if (stereo < 100) {
                int middle = (left + right) / 2;
                left = (int16_t)(middle + (left - middle) * stereo / 100);
                right = (int16_t)(middle + (right - middle) * stereo / 100);
            }
            int drive = drive_noise();
            put(wr++, clip(left + drive), clip(right + drive));
        }
        if (got < 256)
            break;
    }
}
