/* The Amiga's chip registers and chip memory: see chip_h6.c */
#include <stdint.h>

#define H6_CHIP_SIZE    0x200000UL      /* 2 MB, at 68000 address 0 */

void h6_chip_init(uint64_t phys, void *screen);
int h6_chip_write(uint64_t value, uint64_t value2, int size, uint64_t far);
int h6_chip_read(uint64_t *value, uint64_t *value2, int size, uint64_t far);
void h6_chip_tick(void);

/* irq_h6.c */
void h6_irq_init(uintptr_t distributor, uintptr_t cpu_interface);
void h6_irq_start(void);
