/* Tiny genuine Linux x86_64 ELF used to verify the XinM Linux personality. */
.section .text
.global _start
_start:
    movq $1, %rax
    movq $1, %rdi
    leaq message(%rip), %rsi
    movq $message_len, %rdx
    syscall
    movq $60, %rax
    xorq %rdi, %rdi
    syscall
.section .rodata
message:
    .ascii "Hello from a real static Linux ELF running under XinM_OS.\n"
message_len = . - message
