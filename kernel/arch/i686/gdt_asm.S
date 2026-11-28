/* XinM_Kernel - i686 GDT load stub */
.section .text
.global gdt_load
gdt_load:
    movl 4(%esp), %eax
    movl 8(%esp), %edx
    subl $8, %esp
    movw %ax, 0(%esp)
    movl %edx, 2(%esp)
    lgdt (%esp)
    addl $8, %esp
    ljmp $0x08, $1f
1:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    ret
