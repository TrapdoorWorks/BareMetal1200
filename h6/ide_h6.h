/* The A1200's IDE port and Gayle, with up to two hard drives: see ide_h6.c */
#include <stdint.h>

#define H6_IDE_DRIVES   2       /* unit 0 is Device 0 (master), unit 1 is Device 1 (slave) */

/* sectors of a drive that something else holds, read or written: 0, or -1 */
typedef int (*h6_ide_rw_t)(int unit, uint32_t lba, uint32_t count, uint8_t *data, int write);

/* a drive image in memory: a dynamic VHD, or a plain one with its rigid disk block. size is the image's, room is what
 * may be used from that address (a VHD grows as new places are written). 0, or -1 if it is neither, and then the unit
 * is empty. Attaching resets the port */
int h6_ide_attach(int unit, uint8_t *image, uint32_t size, uint32_t room);
/* a drive that something else holds: rw reads or writes its sectors */
void h6_ide_attach_disk(int unit, uint32_t sectors, h6_ide_rw_t rw);
/* no drives: the port is not there */
void h6_ide_detach(void);
/* 1 if a drive is attached and the address is the port's or Gayle's */
int h6_ide_address(uint64_t far);
/* an access by the 68000, size in bytes (1, 2, 4 or 8) */
uint64_t h6_ide_read(uint32_t addr, int size);
void h6_ide_write(uint32_t addr, uint64_t value, int size);
/* 1 while Gayle asks for the level 2 interrupt */
int h6_ide_irq(void);
/* the port as at power on; the drive and what is on it stay */
void h6_ide_reset(void);
