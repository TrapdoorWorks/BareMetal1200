/* The A1200's IDE port and Gayle, with a hard drive held in memory: see ide_h6.c */
#include <stdint.h>

/* a drive image in memory: a dynamic VHD, or a plain one with its rigid disk block. size is the image's, room is what
 * may be used from that address (a VHD grows as new places are written). 0, or -1 if it is neither */
int h6_ide_attach(uint8_t *image, uint32_t size, uint32_t room);
/* a drive that something else holds: rw reads or writes its sectors, 0 or -1 */
void h6_ide_attach_disk(uint32_t sectors, int (*rw)(uint32_t lba, uint32_t count, uint8_t *data, int write));
/* 1 if a drive is attached and the address is the port's or Gayle's */
int h6_ide_address(uint64_t far);
/* an access by the 68000, size in bytes (1, 2, 4 or 8) */
uint64_t h6_ide_read(uint32_t addr, int size);
void h6_ide_write(uint32_t addr, uint64_t value, int size);
/* 1 while Gayle asks for the level 2 interrupt */
int h6_ide_irq(void);
/* the port as at power on; the drive and what is on it stay */
void h6_ide_reset(void);
