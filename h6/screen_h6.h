/* Text on the picture the boot loader left running: see screen_h6.c */
#include <stdint.h>

void screen_init(void *framebuffer, uint32_t width, uint32_t height);
/* the next text goes to the start of this row (0 to 41) */
void screen_row(uint32_t r);
void screen_putc(char c);
extern int screen_text;
