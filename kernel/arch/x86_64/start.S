/* XinM_Kernel - x86_64 kernel entry */
.section .text.boot, "ax"
.global _start
.type _start, @function
_start:
    cli
    cld
    /* RSP and RDI are prepared by the XinM UEFI bootloader. */
    call kmain_early
1:  hlt
    jmp 1b
.size _start, . - _start
