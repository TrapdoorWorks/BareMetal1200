/* Text on the picture the boot loader left running: see screen_h6.c */
#include <stdint.h>

void screen_init(void *framebuffer, uint32_t width, uint32_t height);
/* the next text goes to the start of this row (0 to 41) */
void screen_row(uint32_t r);
void screen_putc(char c);
/* text at a column and row of a picture 1280 wide, for the list of disks; marked: the colours the other way round */
void h6_screen_text(volatile uint32_t *tv, uint32_t col, uint32_t row, const char *text, int marked);
