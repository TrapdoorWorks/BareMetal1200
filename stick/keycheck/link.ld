ENTRY(_start)
SECTIONS
{
    . = 0x45000000;
    .text : { *(.text.start) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) *(.got*) }
    . = ALIGN(8);
    .bss : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(8); __bss_end = .; }
}
