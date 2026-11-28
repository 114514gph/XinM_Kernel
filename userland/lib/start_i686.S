/* XinM userland - i686 entry (cdecl) */
.section .text.start, "ax"
.global _start
.type _start, @function
_start:
    xorl %ebp, %ebp
    movl (%esp), %eax
    leal 4(%esp), %ecx
    pushl %ecx
    pushl %eax
    call main
    addl $8, %esp
    movl %eax, %ebx
    movl $0, %eax
    int $0x80
1:  hlt
    jmp 1b
