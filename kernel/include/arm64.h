/* XinM_Kernel - ARM64 architecture interface */
#ifndef XINM_ARM64_H
#define XINM_ARM64_H

#include "types.h"

/* Exception frame layout shared with vectors.S */
struct arm64_regs {
    u64 x[31];
    u64 sp;
    u64 pc;
    u64 pstate;
    u64 esr;
};

void arm64_vectors_init(void);
void arm64_irq_init(void);
void arm64_timer_init(u32 hz);
void arm64_timer_rearm(void);
u32  arm64_irq_ack(void);
void arm64_irq_eoi(u32 iar);
void arm64_exception_dispatch(struct arm64_regs *r, u64 esr, u64 kind);
void arm64_context_switch(u64 *old_sp, u64 new_sp);
void arm64_user_enter(u64 entry, u64 stack);

#endif
