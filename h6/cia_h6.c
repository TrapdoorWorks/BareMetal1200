/*
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The two 8520 CIAs: timers A and B, their interrupts, the time-of-day counters and the two ports. CIA-A is on the odd
 * bytes of 0xBFE001, CIA-B on the even bytes of 0xBFD000, a register every 256 bytes. Key codes arrive in CIA-A's serial
 * register (keys_h6.c). The floppy drive's lines are passed to and from the chip core (chip_h6.c).
 */

#include <stdint.h>

#include "cia_h6.h"

#define CR_START    0x01
#define CR_ONESHOT  0x08
#define CR_LOAD     0x10
#define CRB_INMODE  0x60
#define CRB_COUNT_A 0x40
#define CRB_ALARM   0x80

#define ICR_TA      0x01
#define ICR_TB      0x02
#define ICR_ALARM   0x04
#define ICR_SP      0x08
#define ICR_FLAG    0x10
#define CRA_SPMODE  0x40        /* the serial line is an output */

struct timer {
    uint16_t count, latch;
    uint8_t cr;
};

struct cia {
    uint8_t pra, prb, ddra, ddrb, sdr, icr, imask;
    uint8_t pins;               /* what port A reads where it is an input */
    struct timer a, b;
    uint32_t tod, alarm, tod_latch;
    uint8_t tod_latched, tod_stopped;
};

static struct cia cia[2];
static uint32_t e_rest;         /* colour clocks not yet an E clock */
static uint32_t line_rest;      /* colour clocks not yet a line */
static int key_taken;           /* the Amiga has acknowledged the last key code */

void cia_reset(void)
{
    for (int i = 0; i < 2; i++) {
        cia[i] = (struct cia){ 0 };
        cia[i].a.count = cia[i].a.latch = 0xffff;
        cia[i].b.count = cia[i].b.latch = 0xffff;
        cia[i].pins = 0xff;
    }
    /* CIA-A: no disk in the drive (CHNG low), head at track 0 (TK0 low) */
    cia[0].pins = 0xeb;
    e_rest = line_rest = 0;
}

/* count a timer down by n; returns how often it ran out */
static uint32_t count(struct timer *t, uint32_t n)
{
    if (n <= t->count) {
        t->count -= n;
        return 0;
    }
    if (t->cr & CR_ONESHOT) {
        t->cr &= ~CR_START;
        t->count = t->latch;
        return 1;
    }
    n -= t->count + 1;
    uint32_t period = t->latch + 1u;
    t->count = t->latch - n % period;
    return 1 + n / period;
}

static void tod_count(struct cia *c, uint32_t n)
{
    if (c->tod_stopped || n == 0)
        return;

    /* did the counter pass the alarm on the way? */
    uint32_t to_alarm = (c->alarm - c->tod) & 0xffffff;
    if (to_alarm != 0 && to_alarm <= n)
        c->icr |= ICR_ALARM;
    c->tod = (c->tod + n) & 0xffffff;
}

/* cck: colour clocks that have passed; frames: vertical blanks among them */
void cia_run(uint32_t cck, uint32_t frames)
{
    e_rest += cck;
    uint32_t e = e_rest / 5;
    e_rest %= 5;
    line_rest += cck;
    uint32_t lines = line_rest / 227;
    line_rest %= 227;

    for (int i = 0; i < 2; i++) {
        struct cia *c = &cia[i];
        uint32_t a_out = 0, b_out = 0;

        if (c->a.cr & CR_START)
            a_out = count(&c->a, e);
        if (c->b.cr & CR_START) {
            if ((c->b.cr & CRB_INMODE) == 0)
                b_out = count(&c->b, e);
            else if ((c->b.cr & CRB_INMODE) == CRB_COUNT_A && a_out)
                b_out = count(&c->b, a_out);
        }
        if (a_out)
            c->icr |= ICR_TA;
        if (b_out)
            c->icr |= ICR_TB;
        /* CIA-A counts vertical blanks, CIA-B lines */
        tod_count(c, i == 0 ? frames : lines);
    }
}

static uint8_t read_register(struct cia *c, int reg)
{
    switch (reg) {
    case 0x0: return (c->pra & c->ddra) | (c->pins & ~c->ddra);
    case 0x1: return (c->prb & c->ddrb) | (0xff & ~c->ddrb);
    case 0x2: return c->ddra;
    case 0x3: return c->ddrb;
    case 0x4: return c->a.count & 0xff;
    case 0x5: return c->a.count >> 8;
    case 0x6: return c->b.count & 0xff;
    case 0x7: return c->b.count >> 8;
    case 0x8: {
        uint32_t t = c->tod_latched ? c->tod_latch : c->tod;
        c->tod_latched = 0;
        return t & 0xff;
    }
    case 0x9: return (c->tod_latched ? c->tod_latch : c->tod) >> 8;
    case 0xa:
        if (!c->tod_latched) {
            c->tod_latch = c->tod;
            c->tod_latched = 1;
        }
        return c->tod_latch >> 16;
    case 0xc: return c->sdr;
    case 0xd: {
        /* reading tells what happened and forgets it */
        uint8_t v = c->icr | ((c->icr & c->imask) ? 0x80 : 0);
        c->icr = 0;
        return v;
    }
    case 0xe: return c->a.cr;
    case 0xf: return c->b.cr;
    default: return 0xff;
    }
}

static void control(struct timer *t, uint8_t value)
{
    if (value & CR_LOAD)
        t->count = t->latch;
    t->cr = value & ~CR_LOAD;
}

static void latch_high(struct timer *t, uint8_t value)
{
    t->latch = (t->latch & 0x00ff) | (value << 8);
    if (t->cr & CR_ONESHOT) {
        t->count = t->latch;
        t->cr |= CR_START;
    } else if (!(t->cr & CR_START)) {
        t->count = t->latch;
    }
}

static void tod_write(struct cia *c, int shift, uint8_t value)
{
    uint32_t mask = 0xffu << shift;

    if (c->b.cr & CRB_ALARM) {
        c->alarm = (c->alarm & ~mask) | ((uint32_t)value << shift);
        return;
    }
    c->tod = (c->tod & ~mask) | ((uint32_t)value << shift);
    if (shift == 16)
        c->tod_stopped = 1;     /* until the low byte is written */
    if (shift == 0)
        c->tod_stopped = 0;
}

static void write_register(struct cia *c, int reg, uint8_t value)
{
    switch (reg) {
    case 0x0: c->pra = value; break;
    case 0x1: c->prb = value; break;
    case 0x2: c->ddra = value; break;
    case 0x3: c->ddrb = value; break;
    case 0x4: c->a.latch = (c->a.latch & 0xff00) | value; break;
    case 0x5: latch_high(&c->a, value); break;
    case 0x6: c->b.latch = (c->b.latch & 0xff00) | value; break;
    case 0x7: latch_high(&c->b, value); break;
    case 0x8: tod_write(c, 0, value); break;
    case 0x9: tod_write(c, 8, value); break;
    case 0xa: tod_write(c, 16, value); break;
    case 0xc: c->sdr = value; break;
    case 0xd:
        if (value & 0x80)
            c->imask |= value & 0x1f;
        else
            c->imask &= ~value;
        break;
    case 0xe:
        /* a key code is acknowledged by driving the serial line for a moment, then letting go */
        if (c == &cia[0] && (c->a.cr & CRA_SPMODE) && !(value & CRA_SPMODE))
            key_taken = 1;
        control(&c->a, value);
        break;
    case 0xf: control(&c->b, value); break;
    }
}

/* CIA-A is selected by address bit 12 being low, CIA-B by bit 13; A sits on the odd bytes, B on the even ones */
uint8_t cia_read(uint32_t addr)
{
    int reg = (addr >> 8) & 15;

    if ((addr & 1) && !(addr & 0x1000))
        return read_register(&cia[0], reg);
    if (!(addr & 1) && !(addr & 0x2000))
        return read_register(&cia[1], reg);
    return 0xff;
}

void cia_write(uint32_t addr, uint8_t value)
{
    int reg = (addr >> 8) & 15;

    if ((addr & 1) && !(addr & 0x1000))
        write_register(&cia[0], reg, value);
    if (!(addr & 1) && !(addr & 0x2000))
        write_register(&cia[1], reg, value);
}

/* CIA-A's port A as written, and which of its bits are outputs: the ports' fire lines are bits 6 and 7 */
void cia_port_a(uint8_t *pra, uint8_t *ddra)
{
    *pra = cia[0].pra;
    *ddra = cia[0].ddra;
}

uint8_t cia_drive_control(void)
{
    return (cia[1].prb & cia[1].ddrb) | (0xff & ~cia[1].ddrb);
}

void cia_drive_status(uint8_t pins)
{
    cia[0].pins = pins;
}

/* the keyboard sends the code turned one bit to the left, and every bit inverted */
void cia_key_send(uint8_t code)
{
    cia[0].sdr = (uint8_t)~((code << 1) | (code >> 7));
    cia[0].icr |= ICR_SP;
    key_taken = 0;
}

int cia_key_taken(void)
{
    return key_taken;
}

void cia_drive_index(void)
{
    cia[1].icr |= ICR_FLAG;
}

int cia_irq(void)
{
    return ((cia[0].icr & cia[0].imask) ? CIA_IRQ_PORTS : 0) | ((cia[1].icr & cia[1].imask) ? CIA_IRQ_EXTER : 0);
}
