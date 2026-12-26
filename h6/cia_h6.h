/* The Amiga's two CIA chips, as much of them as is needed: see cia_h6.c */
#include <stdint.h>

#define CIA_IRQ_PORTS   1       /* CIA-A asks for Paula's PORTS interrupt */
#define CIA_IRQ_EXTER   2       /* CIA-B asks for EXTER */

void cia_reset(void);
void cia_run(uint32_t cck, uint32_t frames);
uint8_t cia_read(uint32_t addr);
void cia_write(uint32_t addr, uint8_t value);
int cia_irq(void);

/* what the floppy drive is wired to: CIA-B port B drives it, CIA-A port A hears from it, its index pulse goes to CIA-B */
uint8_t cia_drive_control(void);
void cia_drive_status(uint8_t pins);
void cia_drive_index(void);

/* the ports' fire lines are driven and read through CIA-A port A: what was written, and which bits are outputs */
void cia_port_a(uint8_t *pra, uint8_t *ddra);

/* the keyboard: a key code (bit 7: up) into CIA-A's serial register, and whether the Amiga has taken it */
void cia_key_send(uint8_t code);
int cia_key_taken(void);
