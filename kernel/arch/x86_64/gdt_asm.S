/* XinM_Kernel - x86_64 GDT load helper */
.section .text
.global gdt_load
gdt_load:
    subq $16, %rsp
    movw %di, (%rsp)
    movq %rsi, 2(%rsp)
    lgdt (%rsp)
    addq $16, %rsp
    ret

.global gdt_reload_cs
gdt_reload_cs:
    pushq $0x08
    leaq 1f(%rip), %rax
    pushq %rax
    lretq
1:
    ret
