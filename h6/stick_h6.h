/* The hard drive as a file on a USB stick: see stick_h6.c */
#include <stdint.h>

/* the stick itself, in 512-byte sectors: 0, or -1 */
typedef int (*stick_raw_t)(uint32_t lba, uint32_t count, void *data, int write);

/* find baremetal/drive.hdf or baremetal/drive.vhd (a fixed one) on the stick; its size in sectors, or 0 */
uint32_t h6_stick_open(stick_raw_t raw);

/* sectors of that file: 0, or -1. Writes go to the stick before it returns */
int h6_stick_rw(uint32_t lba, uint32_t count, uint8_t *data, int write);
