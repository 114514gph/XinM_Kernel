ENTRY(_start)
OUTPUT_FORMAT(elf64-x86-64)
SECTIONS
{
    . = 0x400000;
    .text : {
        *(.text.start)
        *(.text*)
    }
    . = ALIGN(4096);
    .rodata : { *(.rodata*) }
    . = ALIGN(4096);
    .data : { *(.data*) }
    . = ALIGN(4096);
    .bss : { *(.bss*) *(COMMON) }
    . = ALIGN(4096);
    _end = .;
}
