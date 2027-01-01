/* The Amiga's chip registers and chip memory: see chip_h6.c */
#include <stdint.h>

#include "share_h6.h"

#define H6_CHIP_SIZE    0x200000UL      /* 2 MB, at 68000 address 0: the room there is, and the most there can be */

void h6_chip_init(uint64_t phys, void *screen);
/* start_h6.c: the three pictures, and which of them the TV shows */
volatile uint32_t *h6_screen_buffer(int i);
void h6_screen_show(volatile uint32_t *picture);
void h6_wifi_again(void);        /* start_h6.c */
int h6_chip_write(uint64_t value, uint64_t value2, int size, uint64_t far);
int h6_chip_read(uint64_t *value, uint64_t *value2, int size, uint64_t far);
void h6_chip_tick(void);

/* the second core (see chip_h6.c): its program, and the hand-over as the 68000 starts */
struct M68KState;
void h6_core1(void);
int h6_chip_start(struct M68KState *ctx);

/* start_h6.c: the fast memory board's autoconfig; 1 if the address was its */
int h6_board_read(uint64_t *value, int size, uint64_t far);
int h6_board_write(uint64_t value, int size, uint64_t far);
/* what is in the two ports: H6_PORT_* */
void h6_chip_ports(int port0, int port1);
void h6_chip_video(int ntsc);          /* 0 PAL, 1 NTSC */
void h6_chip_memory(uint32_t size);     /* how much of the chip memory the chips see: 512 KB, 1 MB or 2 MB */
/* halt the Amiga with the menu left up, and let it go again with what has been chosen since */
void h6_machine_stop(void);
void h6_machine_start(void);
int h6_machine_stopped(void);
void h6_disk_connect(int count);        /* how many floppy drives the machine sees */
void h6_disk_speed(int times);          /* floppies read at so many times a real drive's speed */
/* start_h6.c: at a reset, take the configuration that was chosen */
void h6_setup_reset(void);
void h6_disk_insert(const void *adf, uint32_t size);
/*
 * The floppy drives' files (adf_h6.c). Before the disk in a drive is changed, h6_floppy_ready() saves what was written,
 * and only then is the new file read; h6_floppy_release() also gives up the old file, for another drive to take. 0, or
 * -1 when the stick would not take it: leave the disk in. h6_disk_eject() refuses once, and then throws the changes away
 */
int h6_floppy_ready(int drive);
int h6_floppy_release(int drive);
/* its motor turns, or what was written is not on the stick yet */
int h6_floppy_drive_busy(int drive);
int h6_disk_eject(int drive);
/* a file that has just been read into a ready drive, as adf. While the Amiga runs the drive is empty for a moment first,
 * so that it sees the change; at_once, for a restart, has no such moment: Kickstart would look in the drive and find
 * nothing */
void h6_disk_change(int drive, const share_entry_t *file, const void *adf, uint32_t size, int at_once);
/* something is not on the stick yet; with motors, or a writable drive still turns */
int h6_floppy_busy(int motors);
/* start_h6.c: the stick has just been written to */
void h6_wrote(void);

/* reset the Amiga, keeping its memory, the hard drive and the disk in DF0. The first only asks, with the chips held; the
 * second is Emu68's, on the 68000's core, and does it */
void h6_reset_request(void);
void h6_machine_reset(void);
/* start_h6.c: the boards want configuring again */
void h6_boards_reset(void);

/* start_h6.c: take a Kickstart-like ROM image and map it at 0xF80000; 0 if it is not one. 512 KB of ROM may be followed by a disk
 * image for DF0 */
int h6_rom_install(const void *image, uint32_t size);

/* start_h6.c: watch the power button (from the loop around the machine) */
void h6_power_poll(void);
/* start_h6.c: restart the A1200, once the stick is at rest (into BareMetal1200 again, if the boot loader can) */
void h6_reboot_request(void);
void h6_linux_request(void);

/* start_h6.c: the floppy light, from what CIA-B tells the drives */
void h6_drive_light(uint8_t prb);

/* irq_h6.c */
void h6_irq_init(uintptr_t distributor, uintptr_t cpu_interface);
void h6_irq_start(void);
