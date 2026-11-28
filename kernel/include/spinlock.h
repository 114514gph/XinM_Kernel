/*
 * XinM_Kernel - spinlocks and basic synchronization
 */
#ifndef XINM_SPINLOCK_H
#define XINM_SPINLOCK_H

#include "types.h"

typedef struct {
    volatile u32 lock;
} spinlock_t;

#define SPINLOCK_INIT { 0 }

static inline void spin_lock(spinlock_t *l)
{
#if defined(__x86_64__) || defined(__i386__)
    while (__atomic_exchange_n(&l->lock, 1, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&l->lock, __ATOMIC_RELAXED))
            __asm__ volatile ("pause");
    }
#else
    while (__atomic_exchange_n(&l->lock, 1, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&l->lock, __ATOMIC_RELAXED))
            __asm__ volatile ("yield");
    }
#endif
}

static inline void spin_unlock(spinlock_t *l)
{
    __atomic_store_n(&l->lock, 0, __ATOMIC_RELEASE);
}

static inline int spin_trylock(spinlock_t *l)
{
    return __atomic_exchange_n(&l->lock, 1, __ATOMIC_ACQUIRE) == 0;
}

#define spin_lock_irqsave(l, flags) do { (flags) = irq_save(); spin_lock(l); } while (0)
#define spin_unlock_irqrestore(l, flags) do { spin_unlock(l); irq_restore(flags); } while (0)

#endif
