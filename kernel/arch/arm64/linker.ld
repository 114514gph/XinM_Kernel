/* XinM_Kernel - ARM64 high-half kernel linker script */
ENTRY(_start)
SECTIONS
{
    . = 0xFFFF000000000000;
    __kernel_start = .;
    .text : ALIGN(4096) {
        *(.text.entry)
        *(.text*)
    }
    .rodata : ALIGN(4096) {
        *(.rodata*)
    }
    .data : ALIGN(4096) {
        *(.data*)
        *(.got*)
    }
    .bss : ALIGN(4096) {
        __bss_start = .;
        *(.bss*)
        *(COMMON)
        __bss_end = .;
    }
    . = ALIGN(4096);
    __kernel_end = .;
}
