/* XinM_Kernel - ARM64 kernel entry */
.section .text.entry, "ax"
.global _start
_start:
    msr daifset, #0xf
    mov x19, x0                 /* boot_info physical */
    mov sp, x1                  /* high-half stack from loader */

    adrp x9, arm64_vectors
    add  x9, x9, :lo12:arm64_vectors
    msr  vbar_el1, x9
    isb

    mov x0, x19
    bl  kmain_early
1:  wfi
    b 1b
