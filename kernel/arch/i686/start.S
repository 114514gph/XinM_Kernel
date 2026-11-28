/* XinM_Kernel - i686 kernel entry (cdecl, no SSE) */
.section .text.boot, "ax"
.global _start
.type _start, @function
_start:
    cli
    cld
    movw $0x3F8, %dx
    movb $0x4B, %al
    outb %al, %dx
    /* ESI = boot_info physical, EDX = stack top (direct-map VA) */
    movl %edx, %esp
    pushl $0
    pushl %esi
    call kmain_early
1:  hlt
    jmp 1b
.size _start, . - _start
