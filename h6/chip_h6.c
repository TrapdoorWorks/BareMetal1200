/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Connects the AGA chip core (aga/) and the CIAs (cia_h6.c) to Emu68 on the H6. The 68000's accesses to the chip
 * registers at 0xDFF000 and the CIAs at 0xBFD000 fault, and Emu68's fault handler hands them here.
 *
 * The chips run on the second core (h6_core1): it keeps bringing them up to date with the time that has passed, which
 * runs the copper, blitter, playfield and CIA timers, puts each finished picture on the TV, and looks after USB and the
 * keyboard. The first core runs the 68000 and only comes here for its accesses; a lock lets the two take turns. What
 * Paula asks for is Emu68's interrupt level, written where the first core looks for it.
 *
 * Without a second core, the first does it all: each access, and a timer interrupt every millisecond (irq_h6.c), first
 * brings the chips up to date.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aga/chipset.h"
#include "../aga/src/internal.h"      /* the display window the Amiga has set */
#include "chip_h6.h"
#include "perf_h6.h"
#include "ftp_h6.h"
#include "api_h6.h"
#include "cia_h6.h"
#include "usb_h6.h"
#include "wifi_h6.h"
#include "joy_h6.h"
#include "keys_h6.h"
#include "screen_h6.h"
#include "audio_h6.h"
#include "ide_h6.h"
#include "dosdir_h6.h"
#include "rtg_h6.h"
#include "bsd_h6.h"
#include "clock_h6.h"
#include "floppy_h6.h"
#include "adf_h6.h"
#include "M68k.h"
#include "support.h"

extern void *calloc(size_t n, size_t size);

static int disks_there = 2;           /* floppy drives connected */

#define TV_W        1280
#define TV_H        720
/* a native picture is the Amiga's display window, as on a 4:3 screen: the TV's full height, black bars at the sides */
#define PIC_W       (TV_H * 4 / 3)
#define LEFT        ((TV_W - PIC_W) / 2)
/* no closer in than this, in the core's pixels: a smaller window stays smaller */
#define VIEW_W      640                             /* 320 lores pixels */
#define VIEW_H      200
#define CCK_PAL     3546895ULL                      /* colour clocks a second */
#define CCK_NTSC    3579545ULL
static uint64_t cck_hz = CCK_PAL;           /* of the standard the machine was started in */
static int ntsc;
#define CCK_HZ      cck_hz
#define FRAME_CCK   70937ULL

static aga_t *aga;
static volatile uint32_t *tv;
static int front;       /* which of h6_screen_buffer()'s the TV shows: 0 is tv, where all but the chips' picture goes */
static uint64_t last;       /* counter value up to which the beam has run */
static int frame_ready, shown;
static int frames;          /* finished and not yet counted by the CIA */
static volatile int wipe;           /* a restart: black until the Amiga shows something again */
#define HOLD        3       /* this many empty frames of an interlaced screen are not shown */
static int ipl;             /* the level Paula asks for */
static struct M68KState *m68k;      /* where its interrupt level goes */
static volatile int core1_here;     /* the second core is waiting to start */
static volatile int threaded;       /* and has the chips */
static uint32_t ticket_next, ticket_now;

#define SLICE_MIN   113             /* half a line: less is not worth a turn */
#define SLICE_MAX   908             /* four lines: the longest the other core waits */

/* a ticket lock: the two cores are served in the order they came */
static void lock(void)
{
    if (!threaded)
        return;
    uint32_t mine = __atomic_fetch_add(&ticket_next, 1, __ATOMIC_RELAXED);
    while (__atomic_load_n(&ticket_now, __ATOMIC_ACQUIRE) != mine)
        __asm__ volatile("yield");
}

static void unlock(void)
{
    if (threaded)
        __atomic_store_n(&ticket_now, ticket_now + 1, __ATOMIC_RELEASE);
}

static inline uint64_t counter(void)
{
    uint64_t v;
    __asm__ volatile("isb; mrs %0, CNTVCT_EL0" : "=r"(v));
    return v;
}

static inline uint64_t counter_hz(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r"(v));
    return v;
}

/* the CPU runs big-endian; the display reads little-endian */
static inline uint32_t le(uint32_t x)
{
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    return __builtin_bswap32(x);
#else
    return x;
#endif
}

/* what is in the two ports: joy_h6.c */
void h6_chip_ports(int port0, int port1)
{
    h6_joy_ports(port0, port1);
}

void usb_h6_mouse(int buttons, int dx, int dy)
{
    if (h6_menu_mouse(buttons, dx, dy)) {
        h6_joy_mouse(0, 0, 0);
        return;
    }
    h6_joy_mouse(buttons, dx, dy);
}

/* for the popup's lists; the Amiga's mouse has none */
void usb_h6_wheel(int notches)
{
    h6_menu_wheel(notches);
}

void usb_h6_pad(int pad, uint16_t state)
{
    h6_joy_pad(pad, state);
}

/* POTGO is where a program asks a CD32 pad for its buttons; the chip core does not keep it */
static void potgo_written(uint32_t reg, uint32_t value, int size)
{
    if (size == 2 && reg == 0x034)
        h6_joy_potgo((uint16_t)value);
    else if (size == 1 && (reg & ~1u) == 0x034)
        h6_joy_potgo((uint16_t)((value & 0xff) * 0x101));
    else if (size == 4 && reg == 0x034)
        h6_joy_potgo((uint16_t)(value >> 16));
    else if (size == 4 && reg == 0x032)
        h6_joy_potgo((uint16_t)value);
}

/* the registers the core leaves to the machine around it */
static uint16_t ext_read(void *user, uint32_t reg)
{
    (void)user;
    switch (reg) {
    case 0x00a:     /* JOY0DAT */
        return h6_joy_dat(0);
    case 0x00c:     /* JOY1DAT */
        return h6_joy_dat(1);
    case 0x016:     /* POTGOR */
        return h6_joy_potgor();
    case 0x018:     /* SERDATR: the serial port is empty */
        return 0x3000;
    }
    return 0;
}

static void frame_done(void *user)
{
    (void)user;
    frame_ready = 1;
    frames++;
}

static void ipl_changed(void *user, int level)
{
    (void)user;
    ipl = level;
}

/* after anything that may have changed the CIAs or Paula: pass their interrupts on */
static void interrupts(void)
{
    int irq = cia_irq();

    /* the CIAs hold their interrupt lines until their ICR is read */
    if (irq & CIA_IRQ_PORTS)
        aga_custom_wput(aga, 0x09c, 0x8008);
    if (h6_ide_irq())                       /* Gayle shares that line */
        aga_custom_wput(aga, 0x09c, 0x8008);
    if (h6_bsd_irq())                       /* bsdsocket.library's board too */
        aga_custom_wput(aga, 0x09c, 0x8008);
    if (irq & CIA_IRQ_EXTER)
        aga_custom_wput(aga, 0x09c, 0xa000);

    if (!m68k || m68k->INTF.IPL == ipl)
        return;
    m68k->INTF.IPL = ipl;
    /* a 68000 that has stopped waits for an event */
    __asm__ volatile("dsb ish; sev");
}

/*
 * How fast the machine is, under the picture, every five seconds: Amiga time as a part of real time, the pictures shown
 * each second (50 is all of them), and where the processor's time goes: the chips, and copying the picture to the TV.
 */
static uint64_t speed_since, speed_cck, speed_chips, speed_copy;
static uint32_t speed_pictures;
static uint64_t speed_cycles;

static void speed_report(uint64_t now, uint64_t hz)
{
    uint64_t span = now - speed_since;

    if (span < 5 * hz)
        return;
    uint64_t cycles;
    __asm__ volatile("mrs %0, PMCCNTR_EL0" : "=r"(cycles));
    if (speed_since) {
        screen_row(39);
        kprintf("[H6] speed %d%%  pictures %d/s  chips %d%%  drawing %d%%  cpu %d MHz   ",
                (int)(speed_cck * 100 * hz / CCK_HZ / span), (int)(speed_pictures * hz / span),
                (int)(speed_chips * 100 / span), (int)(speed_copy * 100 / span),
                /* this core's cycle counter against the fixed 24 MHz timer: the real clock */
                (int)((cycles - speed_cycles) * hz / span / 1000000));
    }
    speed_since = now;
    speed_cycles = cycles;
    speed_cck = speed_chips = speed_copy = 0;
    speed_pictures = 0;
}

/* a span of the window, widened to at least least and kept within 0 to most */
static void span(int *from, int *size, int least, int most)
{
    if (*size < least) {
        *from -= (least - *size) / 2;
        *size = least;
    }
    if (*size > most)
        *size = most;
    if (*from < 0)
        *from = 0;
    if (*from > most - *size)
        *from = most - *size;
}

/*
 * The part of the core's picture to show: what the Amiga's display window covers, same as a real TV would follow it,
 * picture by picture, with no delay of our own. 0 if there was no window at all in this one: then it is as before.
 */
static int view(int *x, int *y, int *w, int *h)
{
    static int now[4] = { 82, 18, VIEW_W, 256 };
    int x0, x1, y0, y1;
    /* the core's own window tracking (pf_finish_line): hires pixels, already past the chipset's beam-position
       offset, which the raw diw_hstart/hstop registers are not */
    int ok = aga_last_frame_window(aga, &x0, &x1, &y0, &y1);
    int seen[4] = { x0, y0, x1 - x0, y1 - y0 + 1 };

    if (ok && seen[2] > 0 && seen[3] > 0) {
        span(&seen[0], &seen[2], VIEW_W, AGA_OUT_W);
        /* NTSC has fewer real lines than AGA_OUT_H, which is PAL-sized: below them the core leaves the picture black */
        span(&seen[1], &seen[3], VIEW_H, aga_active_lines(aga));
        for (int i = 0; i < 4; i++)
            now[i] = seen[i];
    }
    *x = now[0];
    *y = now[1];
    *w = now[2];
    *h = now[3];
    return ok;
}

static void show_tv(void)
{
    if (tv) {
        h6_screen_show(tv);
        front = 0;
    }
}

/*
 * Is the display window elsewhere than in the last frame of the same field? The two fields woven together are then not of
 * one picture: a screen being dragged would show a comb
 */
static int moved(int field)
{
    static int was[2][4];
    int is[4] = { 0 }, differs = 0;

    aga_last_frame_window(aga, &is[0], &is[1], &is[2], &is[3]);
    for (int i = 0; i < 4; i++) {
        differs |= is[i] != was[field][i];
        was[field][i] = is[i];
    }
    return differs;
}

/*
 * An interlaced screen whole, by its own lines from its top, wherever on the TV it was when each was last seen. The core
 * weaves the two fields together where they were drawn; while the screen is dragged those are two places. The lines the
 * newest field does not have are then taken from here, so the picture keeps all of them as it moves
 */
#define WHOLE_LINES (2 * AGA_OUT_H)
#define WHOLE_AGE   8       /* frames: after longer than that it may be another screen */
static uint32_t *whole;
static uint8_t whole_has[WHOLE_LINES];
static int16_t old_from[WHOLE_LINES], old_to[WHOLE_LINES];      /* the part of a line beside which the picture has changed since */
static uint32_t whole_frame, frame_number = WHOLE_AGE;
static int whole_x0, whole_x1;

/* how badly the field fits what is known, with the screen's top in that row of the woven picture */
static uint32_t misfit(const uint32_t *src, int field, int y0, int y1, int top)
{
    uint32_t wrong = 0, seen = 0;

    for (int y = y0; y <= y1; y++) {
        int c = 2 * y + field - top;
        if (c < 0 || c >= WHOLE_LINES || !whole_has[c])
            continue;
        const uint32_t *is = src + (2 * y + field) * AGA_OUT_W, *was = whole + c * AGA_OUT_W;
        for (int x = y & 3; x < AGA_OUT_W; x += 4)
            wrong += is[x] != was[x];
        seen++;
    }
    return seen ? wrong * 64 / seen : ~0u;
}

/*
 * The newest field's lines into it. Returns the row of the woven picture the screen's top is in. The window tells that
 * only to within a line: with the screen an odd number of lines down, the two fields change roles, and which lines this
 * one has is seen by comparing. still: both fields are of the same place
 */
static int whole_take(const uint32_t *src, int field, int still)
{
    static int first[2];
    int x0 = 0, x1 = 0, y0 = 0, y1 = 0;

    aga_last_frame_window(aga, &x0, &x1, &y0, &y1);
    y0 = y0 < 0 ? 0 : y0;
    y1 = y1 >= AGA_OUT_H ? AGA_OUT_H - 1 : y1;
    if (!whole && !(whole = calloc(WHOLE_LINES * AGA_OUT_W, sizeof *whole)))
        return 0;
    if (frame_number - whole_frame > WHOLE_AGE || x0 != whole_x0 || x1 != whole_x1)
        for (int c = 0; c < WHOLE_LINES; c++)
            whole_has[c] = 0;
    whole_frame = frame_number;
    whole_x0 = x0;
    whole_x1 = x1;
    first[field] = 2 * y0 + field;
    int top = first[field];
    if (still) {
        top = first[0] < first[1] ? first[0] : first[1];
    } else {
        static const int8_t tries[] = { 0, -1, 1, -2 };
        uint32_t least = ~0u;
        for (int i = 0; i < (int)sizeof tries && least; i++) {
            uint32_t wrong = misfit(src, field, y0, y1, first[field] + tries[i]);
            if (wrong < least) {
                least = wrong;
                top = first[field] + tries[i];
            }
        }
    }
    for (int y = y0; y <= y1; y++) {
        int c = 2 * y + field - top;
        if (c < 0 || c >= WHOLE_LINES)
            continue;
        const uint64_t *from = (const uint64_t *)(src + (2 * y + field) * AGA_OUT_W);
        uint64_t *to = (uint64_t *)(whole + c * AGA_OUT_W);
        int first_new = AGA_OUT_W, last_new = -1;
        for (int x = 0; x < AGA_OUT_W / 2; x++)
            if (to[x] != from[x]) {
                to[x] = from[x];
                first_new = first_new == AGA_OUT_W ? 2 * x : first_new;
                last_new = 2 * x + 1;
            }
        /* the lines beside it are then old there, until they come themselves: the mouse pointer, or a window drawn in */
        for (int n = c - 1; n <= c + 1 && whole_has[c] && last_new >= 0; n += 2)
            if (n >= 0 && n < WHOLE_LINES) {
                old_from[n] = first_new < old_from[n] ? (int16_t)first_new : old_from[n];
                old_to[n] = last_new > old_to[n] ? (int16_t)last_new : old_to[n];
            }
        old_from[c] = AGA_OUT_W;
        old_to[c] = -1;
        whole_has[c] = 1;
    }
    return top;
}

/*
 * The chips' picture is drawn into the one of three that was shown longest ago, and the TV goes over to it between two
 * refreshes: drawn over the picture on the screen it would tear. A bit of shown says that picture has its black sides
 */
static void present(void)
{
    const uint32_t *src = aga_framebuffer(aga);
    /* an interlaced picture comes with both its fields woven together, twice as many lines */
    int field = 0;
    uint32_t fields = aga_frame_woven(aga, &field) ? 2 : 1;
    int vx, vy, vw, vh;
    int window = view(&vx, &vy, &vw, &vh);

    /* as an interlaced screen is dragged Kickstart frees its copper list a moment before the next one is used, and the
     * frames between have nothing in them: the picture before stays. An empty screen is still shown, HOLD frames later */
    static int empty;
    int after_empty = empty;
    empty = window ? 0 : empty + 1;
    int alone = fields == 2 && (moved(field) | (after_empty != 0));     /* then only the newest field's lines */
    frame_number++;
    if (fields == 2 && empty && empty <= HOLD)
        return;
    int screen_top = fields == 2 && window ? whole_take(src, field, !alone) : 0;

    int next = (front + 1) % 3;
    volatile uint32_t *out = h6_screen_buffer(next);
    if (!(shown & 1 << next)) {
        /* the first picture: wipe Emu68's messages, or whatever this memory held */
        for (uint32_t i = 0; i < TV_W * TV_H; i++)
            out[i] = 0;
        shown |= 1 << next;
    }
    /* one line at a time is scaled in ordinary memory, then written out as often as it is tall */
    static union {
        uint64_t two[PIC_W / 2];
        uint32_t one[PIC_W];
    } line;
    uint32_t made = ~0u, top = vy * fields, bottom = (vy + vh) * fields - 1;

    for (uint32_t y = 0; y < TV_H; y++) {
        uint32_t from = top + y * (vh * fields) / TV_H;
        if (from != made) {
            /* a line the newest field does not have: what is known to be there on the screen. Where nothing is, as at the edge
             * a screen comes in from, halfway between the lines above and below it, which are of the newest */
            int c = (int)from - screen_top, known = window && whole && c >= 0 && c < WHOLE_LINES && whole_has[c];
            int missing = alone && (from & 1) != (uint32_t)field;
            uint32_t above = from, below = from;
            if (missing && !known) {
                above = from > top ? from - 1 : from + 1;
                below = from < bottom ? from + 1 : from - 1;
            }
            const uint32_t *a = src + above * AGA_OUT_W + vx, *b = src + below * AGA_OUT_W + vx;
            if (missing && known) {
                static uint32_t mixed[AGA_OUT_W];
                const uint32_t *is = whole + c * AGA_OUT_W;
                if (old_to[c] >= 0) {           /* there, and only there, halfway between its neighbours */
                    const uint32_t *p = src + (from > top ? from - 1 : from + 1) * AGA_OUT_W;
                    const uint32_t *q = src + (from < bottom ? from + 1 : from - 1) * AGA_OUT_W;
                    for (int x = 0; x < AGA_OUT_W; x++)
                        mixed[x] = x < old_from[c] || x > old_to[c] ? is[x] : (p[x] & q[x]) + (((p[x] ^ q[x]) & 0xfefefefe) >> 1);
                    is = mixed;
                }
                a = b = is + vx;
            }
            if (a == b)
                for (uint32_t x = 0; x < PIC_W; x++)
                    line.one[x] = le(a[x * vw / PIC_W]);
            else
                for (uint32_t x = 0; x < PIC_W; x++) {
                    uint32_t i = x * vw / PIC_W;
                    line.one[x] = le((a[i] & b[i]) + (((a[i] ^ b[i]) & 0xfefefefe) >> 1));  /* the mean of each colour */
                }
            made = from;
        }
        volatile uint64_t *row = (volatile uint64_t *)(out + y * TV_W + LEFT);
        for (uint32_t x = 0; x < PIC_W / 2; x++)
            row[x] = line.two[x];
    }
    h6_screen_show(out);
    front = next;
}

static void catch_up(void)
{
    uint64_t now = counter(), hz = counter_hz();
    uint64_t cck = (now - last) * CCK_HZ / hz;

    if (cck < (threaded ? SLICE_MIN : 1))
        return;
    if (cck > FRAME_CCK) {      /* too far behind: drop the time, keep the beam */
        cck = FRAME_CCK;
        last = now - cck * hz / CCK_HZ;
    }
    if (threaded && cck > SLICE_MAX)
        cck = SLICE_MAX;
    last += cck * hz / CCK_HZ;

    uint64_t start = counter();
    aga_run_cycles(aga, (int)cck);
    cia_run((uint32_t)cck, frames);
    frames = 0;
    speed_chips += counter() - start;
    speed_cck += cck;
}

/*
 * Copy a finished picture to the TV. Only the core that runs the chips draws, so the picture holds still meanwhile
 * without the lock, and the 68000 is not kept waiting for the copy.
 *
 * The copy takes longer than the whole vertical blank, and the beam the 68000 reads runs on meanwhile. So it starts only
 * when the top of the next frame has passed: Kickstart's interrupt there sets the copper list of an interlaced screen
 * only before line 12, and else leaves the one it had, which it may have freed (a dragged screen went blank). It has to
 * start before AGA_OUT_TOP: from there on an interlaced frame is drawn into the same picture. A turn is SLICE_MAX.
 */
#define COPY_LINE   16

static void show_frame(void)
{
    if (tv && wipe) {
        wipe = 0;
        for (uint32_t i = 0; i < TV_W * TV_H; i++)
            tv[i] = 0;
        show_tv();
        shown = 0;
    }
    if (tv && h6_rtg_active()) {
        /* as the chips' picture: drawn where it is not seen, and shown whole. As often as the TV shows one, 60 times a
         * second, but never for more than half the time, which the chips need too */
        uint64_t start = counter(), hz = counter_hz();
        static uint64_t due;
        shown = 0;                      /* wipe the screen when the chips' picture is back */
        if (start >= due) {
            int next = (front + 1) % 3;
            h6_rtg_show(h6_screen_buffer(next));
            h6_screen_show(h6_screen_buffer(next));
            front = next;
            uint64_t end = counter();
            if (!threaded)
                last += end - start;    /* one core: the beam stands still while the picture is copied */
            speed_copy += end - start;
            speed_pictures++;
            due = end + (end - start);
            if (due < start + hz / 60)
                due = start + hz / 60;
        }
        frame_ready = 0;
        return;
    }
    if (!frame_ready || aga_get_vpos(aga) < COPY_LINE)
        return;
    frame_ready = 0;
    if (tv) {                   /* with no bitplanes too: a picture can be background colour alone */
        uint64_t start = counter();
        present();
        uint64_t end = counter();
        if (!threaded)
            last = end;         /* one core: the beam stands still while the picture is copied */
        speed_copy += end - start;
        speed_pictures++;
    }
}

/* ---- what the Amiga writes to a floppy goes into its .adf file: adf_h6.c ---- */

static int floppy_stored;               /* sectors have gone to the stick since it was last asked to keep them */

static int floppy_raw(uint32_t lba, uint32_t count, void *data, int write)
{
    if (write)
        floppy_stored = 1;
    return usb_h6_disk(lba, count, data, write);
}

/* have the stick keep them, and let the power button know */
static void floppy_sync(void)
{
    if (!floppy_stored)
        return;
    floppy_stored = 0;
    usb_h6_disk_flush();                /* many sticks do not know the command: nothing to do about that */
    h6_wrote();
}

static void floppy_save(void)
{
    static int told;

    if (!aga)
        return;
    int r = h6_disk_poll(aga, (uint32_t)(counter() / (counter_hz() / 1000)));
    floppy_sync();
    if (r == -1 && !told)
        kprintf("[H6] a floppy could not be saved, trying again\n");
    else if (r == -2)
        kprintf("[H6] the stick has changed: a floppy is now write protected, its changes are lost\n");
    if (r)
        told = r == -1;
}

int h6_floppy_busy(int motors)
{
    return aga && h6_disk_busy(aga, motors);
}

/* the time since *at goes to a job, and *at moves on (perf_h6.c) */
static void timed(int job, uint64_t *at)
{
    uint64_t now = counter();
    h6_perf_add(job, now - *at);
    *at = now;
}

int h6_floppy_drive_busy(int drive)
{
    int dirty = 0;

    if (!aga)
        return 0;
    aga_disk_image(aga, drive, 0, &dirty);
    return aga_disk_motor(aga, drive) || (h6_adf_writable(drive) && dirty);
}

/* every ten seconds in which Wi-Fi carried something, what became of it: for finding what slows it */
static void wifi_log(void)
{
    static uint64_t next;
    static h6_wifi_counts_t was;
    h6_wifi_counts_t n;
    uint32_t done, failed;
    int code;

    if (!h6_wifi_joining() || counter() < next)
        return;
    next = counter() + 10 * counter_hz();
    h6_wifi_counts(&n);
    if (n.data_in - was.data_in + n.sent - was.sent >= 50) {
        usb_h6_wifi_sent(&done, &failed, &code);
        kprintf("[WIFI] in %u (again %u, unused %u), by rate %u %u %u, %d dBm, joins %u\n", n.data_in - was.data_in,
                n.retried - was.retried, n.unused - was.unused, n.rate[0] - was.rate[0], n.rate[1] - was.rate[1],
                n.rate[2] - was.rate[2], n.signal, n.joins);
        kprintf("[WIFI] out %u (no room %u, USB failed %u), answered %u, not %u, sent again %u\n",
                n.sent - was.sent, n.refused - was.refused, failed, n.acked - was.acked, n.unacked - was.unacked,
                n.tries - was.tries);
    }
    was = n;
}

/* one turn of the machine around the 68000 */
static void machine(void)
{
    lock();
    h6_power_poll();
    uint64_t at = counter();
    usb_h6_poll();
    usb_h6_service_ports();
    usb_h6_service_hubs();
    h6_wifi_again();
    timed(H6_PERF_USB, &at);
    catch_up();
    timed(H6_PERF_CHIPS, &at);
    floppy_save();
    timed(H6_PERF_DISKS, &at);
    h6_audio_poll(aga);
    timed(H6_PERF_SOUND, &at);
    h6_bsd_poll();
    timed(H6_PERF_NETWORK, &at);
    h6_dosdir_poll((uint32_t)(counter() / (counter_hz() / 1000)));
    usb_h6_queue_idle();
    timed(H6_PERF_DISKS, &at);
    h6_api_poll();
    h6_access_poll();
    timed(H6_PERF_API, &at);
    h6_clock_poll();
    h6_keys_tick();
    at = counter();
    int menu = h6_menu_poll(tv);
    timed(H6_PERF_MENU, &at);
    /* after the menu, which lets go of the store each turn */
    h6_ftp_poll((uint32_t)(counter() / (counter_hz() / 1000)));
    wifi_log();
    timed(H6_PERF_NETWORK, &at);
    h6_joy_withhold(h6_menu_showing());
    interrupts();
    unlock();
    if (menu) {
        show_tv();
        shown = 0;                      /* wipe the list off when it closes */
        frame_ready = 0;
    } else {
        at = counter();
        show_frame();
        timed(H6_PERF_SCREEN, &at);
    }
    speed_report(counter(), counter_hz());
}

static volatile int stopped = 1;        /* until something explicitly starts it, nothing is running */

int h6_machine_stopped(void)
{
    return stopped;
}

void h6_machine_stop(void)
{
    stopped = 1;
    h6_reset_request();             /* nothing before the 68000 runs: h6_chip_start() asks again */
}

void h6_machine_start(void)
{
    stopped = 0;
    __asm__ volatile("dsb ish; sev");
}

/* from the timer interrupt, which is only on once the 68000 runs, and only without a second core */
void h6_chip_tick(void)
{
    if (aga)
        machine();
}

/* the second core: it waits for the 68000 to be about to start, then keeps the machine going */
void h6_core1(void)
{
    core1_here = 1;
    __asm__ volatile("dsb ish; sev");
    while (!threaded)
        __asm__ volatile("wfe");
    last = counter();
    for (;;)
        machine();
}

/* on the first core, as the 68000 is about to start; 1 if the second core takes the chips */
int h6_chip_start(struct M68KState *ctx)
{
    m68k = ctx;
    if (stopped) {                  /* no default configuration: wait on the menu for one to be started */
        m68k->INTF.RESET = 1;
        h6_menu_open();
    }
    if (!core1_here || !aga)
        return 0;
    threaded = 1;
    __asm__ volatile("dsb ish; sev");
    return 1;
}

/* around an access by the 68000: the chips as they are now, then the interrupts that follow from it */
static void enter(void)
{
    lock();
    if (!threaded)
        catch_up();
}

static void leave(void)
{
    interrupts();
    unlock();
    if (!threaded) {
        if (h6_menu_poll(tv))
            show_tv();
        else
            show_frame();
    }
}

/* the CIAs answer all over their 64 KB */
/* what CIA-A hears from the drive; with none selected: no disk, head at track 0 */
static void drive_status(void)
{
    uint8_t bits;
    uint8_t pins = aga_disk_cia_pra(aga, &bits) ? (0xc3 | (bits & 0x3c)) : 0xeb;
    /* and the two ports' fire lines: the left mouse button, a joystick's fire */
    cia_drive_status(pins & (uint8_t)~h6_joy_fire());
}

static void disk_index(void *user, int drive)
{
    (void)user;
    (void)drive;
    cia_drive_index();
}

static int cia_address(uint64_t far)
{
    return aga && far >= 0x00bf0000 && far <= 0x00bfffff;
}

static int chip_address(uint64_t *far)
{
    /* one wrap around the address space, as Emu68 allows elsewhere */
    if ((*far >> 32) == 1 || (*far >> 32) == 0xffffffff)
        *far &= 0xffffffff;
    /* With no memory at 0xC00000 the chip registers show through there, which is how Kickstart finds that out. Between
     * lie the IDE port and the clock. */
    return aga && ((*far >= 0x00c00000 && *far < 0x00da0000) || (*far >= 0x00df0000 && *far < 0x00e00000));
}

/*
 * Places with nothing there: all of the 68000's addresses below the H6's memory and above it. Kickstart looks around;
 * without this, Emu68 would pass what it writes on to the H6's own registers.
 */
static int nothing_there(uint64_t far)
{
    return aga && (far < 0x40000000 || (far >= 0x80000000 && far <= 0xffffffff && far != 0xdeadbeef));
}

int h6_chip_write(uint64_t value, uint64_t value2, int size, uint64_t far)
{
    /* a socket call: the network stack's other user is the machine's loop */
    if (aga && h6_bsd_address(far)) {
        enter();
        h6_bsd_write(far, value, size);
        leave();
        return 1;
    }
    /* the directory drive reads the stick: keep the other users of the stick out */
    if (aga && h6_dosdir_address(far)) {
        enter();
        uint32_t reads = h6_perf_runs(H6_PERF_STICK_READ), writes = h6_perf_runs(H6_PERF_STICK_WRITE), kind;
        h6_dosdir_write(far, value, size);
        if (h6_dosdir_kind(&kind))
            h6_perf_packet(kind, h6_perf_runs(H6_PERF_STICK_READ) - reads, h6_perf_runs(H6_PERF_STICK_WRITE) - writes);
        leave();
        return 1;
    }
    if (aga && h6_ide_address(far)) {
        enter();
        if (size == 16) {
            h6_ide_write(far, value, 8);
            h6_ide_write(far + 8, value2, 8);
        } else {
            h6_ide_write(far, value, size);
        }
        leave();
        return 1;
    }
    if (!chip_address(&far)) {
        if (aga && h6_clock_address(far)) {
            enter();
            h6_clock_write((uint32_t)far, value, size);
            leave();
            return 1;
        }
        if (!cia_address(far))
            return h6_board_write(value, size, far) || nothing_there(far);   /* and the ROM: writes are dropped */
        enter();
        /* byte by byte, the first one highest */
        for (int i = 0; i < size && i < 8; i++) {
            cia_write(far + i, value >> (8 * (size - 1 - i)));
            uint8_t pra, ddra;
            cia_port_a(&pra, &ddra);
            h6_joy_cia(pra, ddra);                  /* a CD32 pad's clock */
            uint8_t prb = cia_drive_control();
            static uint8_t was = 0xff;
            /* STEP (bit 0) going low with a connected drive selected (bits 3 to 6, low): the head moves */
            if ((was & 1) && !(prb & 1) && (~prb >> 3 & ((1u << disks_there) - 1)))
                h6_audio_step();
            was = prb;
            aga_disk_cia_prb(aga, prb);
            h6_drive_light(cia_drive_control());
        }
        leave();
        return 1;
    }
    enter();

    uint32_t reg = far & 0x1ff;
    switch (size) {
    case 1:
    case 2:
    case 4:
        aga_write(aga, reg, (uint32_t)value, size);
        potgo_written(reg, (uint32_t)value, size);
        break;
    case 16:
        aga_write(aga, reg + 8, (uint32_t)(value2 >> 32), 4);
        aga_write(aga, reg + 12, (uint32_t)value2, 4);
        __attribute__((fallthrough));         /* to the first eight bytes */
    case 8:
        aga_write(aga, reg, (uint32_t)(value >> 32), 4);
        aga_write(aga, reg + 4, (uint32_t)value, 4);
        break;
    }
    leave();
    return 1;
}

int h6_chip_read(uint64_t *value, uint64_t *value2, int size, uint64_t far)
{
    if (aga && h6_bsd_address(far)) {
        enter();
        *value = h6_bsd_read(far, size);
        leave();
        return 1;
    }
    if (aga && h6_ide_address(far)) {
        enter();
        if (size == 16) {
            *value = h6_ide_read(far, 8);
            *value2 = h6_ide_read(far + 8, 8);
        } else {
            *value = h6_ide_read(far, size);
        }
        leave();
        return 1;
    }
    if (!chip_address(&far)) {
        if (aga && h6_clock_address(far)) {
            enter();
            *value = h6_clock_read((uint32_t)far, size);
            leave();
            return 1;
        }
        if (!cia_address(far)) {
            if (h6_board_read(value, size, far))
                return 1;
            if (!nothing_there(far))
                return 0;
            *value = size >= 8 ? ~0ULL : (1ULL << (8 * size)) - 1;
            if (size == 16)
                *value2 = ~0ULL;
            return 1;
        }
        enter();
        drive_status();
        uint64_t v = 0;
        for (int i = 0; i < size && i < 8; i++)
            v = v << 8 | cia_read(far + i);
        *value = v;
        leave();
        return 1;
    }
    enter();

    uint32_t reg = far & 0x1ff;
    switch (size) {
    case 1:
    case 2:
    case 4:
        *value = aga_read(aga, reg, size);
        break;
    case 16:
        *value2 = (uint64_t)aga_read(aga, reg + 8, 4) << 32;
        *value2 |= aga_read(aga, reg + 12, 4);
        __attribute__((fallthrough));         /* to the first eight bytes */
    case 8:
        *value = (uint64_t)aga_read(aga, reg, 4) << 32;
        *value |= aga_read(aga, reg + 4, 4);
        break;
    }
    leave();
    return 1;
}

/* phys: 2 MB of memory that Emu68 has been told nothing about. screen: the 1280x720 picture, or NULL. */
void h6_chip_init(uint64_t phys, void *screen)
{
    uint8_t *ram = (uint8_t *)(0xffffff9000000000UL + phys);    /* Emu68's own view of all memory */

    for (uint32_t i = 0; i < H6_CHIP_SIZE / 8; i++)
        ((uint64_t *)ram)[i] = 0;

    aga_config_t cfg = { .blit_immediate = 1, .render = 1, .weave = 1, .ntsc = ntsc };     /* weave: the flicker fixer */
    aga = aga_create(ram, H6_CHIP_SIZE, &cfg);
    if (!aga) {
        kprintf("[H6] no memory for the chip core\n");
        return;
    }
    aga_hooks_t hooks = { .frame_done = frame_done, .ipl_changed = ipl_changed, .disk_index = disk_index, .ext_read = ext_read };
    aga_set_hooks(aga, &hooks);

    cia_reset();
    tv = screen;
    last = counter();
    kprintf("[H6] chip registers connected, %d KB of chip memory\n", (int)(H6_CHIP_SIZE >> 10));
}

/* an ADF image for DF0, write protected: the core keeps its own copy */
void h6_disk_insert(const void *adf, uint32_t size)
{
    if (!aga)
        return;
    h6_adf_close(0);                    /* this one has no file to save to */
    if (aga_disk_insert(aga, 0, adf, size, 1) == 0)
        kprintf("[H6] disk image in DF0\n");
    else
        kprintf("[H6] that is not a disk image\n");
}

/* before the Amiga starts, or with it held in reset: the chips take a new standard only from a reset */
void h6_chip_video(int to_ntsc)
{
    cck_hz = to_ntsc ? CCK_NTSC : CCK_PAL;
    if (ntsc != to_ntsc) {
        ntsc = to_ntsc;
        if (aga) {
            aga_set_ntsc(aga, ntsc);
            aga_reset(aga);
        }
    }
}

/* likewise: the chips' addresses wrap around at the end of their memory, as on a machine with less than 2 MB */
void h6_chip_memory(uint32_t size)
{
    if (aga)
        aga->chipmask = size - 1;
}

void h6_disk_connect(int count)
{
    disks_there = count;
    if (aga)
        aga_disk_connect(aga, count);
}

void h6_disk_speed(int times)
{
    if (aga)
        aga_disk_speed(aga, times);
}

int h6_floppy_ready(int drive)
{
    int r = aga ? h6_disk_ready(aga, drive) : 0;
    floppy_sync();
    return r;
}

int h6_floppy_release(int drive)
{
    int r = aga ? h6_disk_release(aga, drive) : 0;
    floppy_sync();
    return r;
}

void h6_disk_change(int drive, const share_entry_t *file, const void *adf, uint32_t size, int at_once)
{
    if (aga && h6_disk_put(aga, drive, floppy_raw, file, adf, size, at_once))
        kprintf("[H6] that disk did not go in\n");
}

int h6_disk_eject(int drive)
{
    int r = aga ? h6_disk_take(aga, drive) : 0;
    floppy_sync();
    return r;
}

void h6_reset_request(void)
{
    if (!m68k)
        return;
    m68k->INTF.RESET = 1;
    __asm__ volatile("dsb ish; sev");
}

void h6_machine_reset(void)
{
    lock();
    aga_disk_settle(aga);               /* a floppy write under way is not to be lost */
    aga_reset(aga);
    cia_reset();
    h6_keys_reset();
    h6_joy_reset();
    h6_clock_reset();
    if (!stopped)
        h6_menu_close();
    h6_ide_reset();
    h6_setup_reset();
    h6_boards_reset();
    ipl = 0;
    m68k->INTF.IPL = 0;
    m68k->INTF.RESET = 0;
    last = counter();
    frame_ready = 0;
    shown = 0;
    wipe = 1;
    unlock();
    kprintf("[H6] reset\n");
    if (!stopped)
        return;
    /* the 68000 stays here; the other core, or this loop, keeps the menu going */
    while (stopped) {
        if (threaded)
            __asm__ volatile("wfe");
        else
            machine();
    }
    lock();
    aga_reset(aga);
    cia_reset();
    h6_joy_reset();
    h6_ide_reset();
    h6_setup_reset();
    h6_boards_reset();
    ipl = 0;
    m68k->INTF.IPL = 0;
    m68k->INTF.RESET = 0;
    last = counter();
    frame_ready = 0;
    wipe = 1;
    unlock();
    kprintf("[H6] started\n");
}
