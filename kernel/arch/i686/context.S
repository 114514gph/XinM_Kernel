/* XinM_Kernel - i686 context switch (cdecl) */
.section .text
.global context_switch
context_switch:
    movl 4(%esp), %eax      /* old_rsp pointer */
    movl 8(%esp), %edx      /* new_rsp */
    pushfl
    pushl %ebp
    pushl %ebx
    pushl %esi
    pushl %edi
    movl %esp, (%eax)
    movl %edx, %esp
    popl %edi
    popl %esi
    popl %ebx
    popl %ebp
    popfl
    ret
