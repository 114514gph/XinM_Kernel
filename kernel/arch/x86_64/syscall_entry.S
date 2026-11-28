/* XinM_Kernel - Linux SYSCALL instruction entry (x86_64) */
.section .text
.global syscall_entry
.extern exception_dispatch
.extern g_syscall_kstack
.extern syscall_user_rsp

syscall_entry:
    /* SYSCALL leaves RSP on the user stack.  IF is masked by FMASK. */
    movq %rsp, syscall_user_rsp(%rip)
    movq g_syscall_kstack(%rip), %rsp
    testq %rsp, %rsp
    jz 1f

    pushq $0x1B                 /* user SS */
    pushq syscall_user_rsp(%rip) /* user RSP */
    pushq %r11                  /* user RFLAGS */
    pushq $0x23                 /* user CS */
    pushq %rcx                  /* user RIP */
    pushq $0                    /* error */
    pushq $0x81                 /* vector: Linux syscall */

    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    movq %rsp, %rdi
    call exception_dispatch

    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    addq $16, %rsp
    iretq
1:
    /* No kernel stack configured: fail closed rather than corrupt memory. */
    cli
2:  hlt
    jmp 2b
