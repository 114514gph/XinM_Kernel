/* XinM userland - ARM64 entry */
.section .text.start, "ax"
.global _start
_start:
    mov x29, #0
    mov x30, #0
    mov x0, #0
    mov x1, #0
    bl main
    mov x8, #0          /* SYS_EXIT */
    svc #0
1:  wfe
    b 1b
