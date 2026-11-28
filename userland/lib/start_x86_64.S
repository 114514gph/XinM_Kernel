/* XinM userland - x86_64 entry */
.section .text.start, "ax"
.global _start
.type _start, @function
_start:
    xorq %rbp, %rbp
    movq (%rsp), %rdi      /* argc */
    leaq 8(%rsp), %rsi     /* argv */
    andq $-16, %rsp
    call main
    movl %eax, %edi
    movl $0, %eax          /* SYS_EXIT */
    int $0x80
1:  hlt
    jmp 1b
