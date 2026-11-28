/*
 * XinM_Kernel - round-robin priority scheduler (SMP-ready structure, UP active)
 */
#include "sched.h"
#include "mm.h"
#include "string.h"
#include "kprintf.h"
#include "syscall.h"
#include "irq.h"
#include "x86_setup.h"
#include "spinlock.h"
#include "vfs.h"
#if defined(__aarch64__)
#include "arm64.h"
#endif

#define KERNEL_STACK_SIZE (16 * 1024)
#define BOOT_TASK_PRIORITY 8

struct task *current;
volatile u64 g_ticks;

static struct task *g_tasks;
static u64 g_next_pid = 1;
static u64 g_task_count;
static u32 g_sched_active;
static struct task g_boot_task;
static struct task *g_idle_task;
static spinlock_t sched_lock = SPINLOCK_INIT;

extern void context_switch(u64 *old_rsp, u64 new_rsp);
static void user_entry_trampoline(void) NORETURN;

static void task_entry(void)
{
    irq_enable();
    struct task *t = current;
    if (t && t->entry)
        t->entry(t->arg);
    task_exit(0);
}

static void idle_entry(void *arg)
{
    (void)arg;
    for (;;) {
        task_reap_zombies();
#if defined(__aarch64__)
        __asm__ volatile ("wfi");
#else
        __asm__ volatile ("sti; hlt");
#endif
    }
}

static void task_link(struct task *t)
{
    irq_flags_t f = irq_save();
    spin_lock(&sched_lock);
    t->next_all = g_tasks;
    g_tasks = t;
    g_task_count++;
    spin_unlock(&sched_lock);
    irq_restore(f);
}

static struct task *task_alloc(const char *name, u8 priority)
{
    struct task *t = kzalloc(sizeof(struct task));
    if (!t) return NULL;
    t->pid = g_next_pid++;
    strncpy(t->name, name ? name : "task", TASK_NAME_LEN - 1);
    t->state = TASK_READY;
    t->priority = priority;
    t->default_slice = 4;
    t->timeslice = 4;
    t->refcount = 1;
    return t;
}

static u64 prepare_kernel_stack(struct task *t)
{
#if defined(__aarch64__)
    u64 top = (t->kstack_base + t->kstack_size) & ~0xFULL;
    u64 *frame = (u64 *)(uintptr_t)(top - 96);
    memset(frame, 0, 96);
    frame[11] = (u64)(uintptr_t)task_entry;   /* x30 / return address */
    return top - 96;
#elif defined(__i386__)
    u32 top = (u32)(t->kstack_base + t->kstack_size) & ~0xFu;
    u32 *stk = (u32 *)top;
    stk[-1] = (u32)(uintptr_t)task_entry;
    stk[-2] = 0x202;
    stk[-3] = 0;
    stk[-4] = 0;
    stk[-5] = 0;
    stk[-6] = 0;
    return (u64)(uintptr_t)&stk[-6];
#else
    u64 top = t->kstack_base + t->kstack_size;
    u64 sp = (top & ~0xFULL) - 8;
    u64 *stk = (u64 *)sp;
    stk[-1] = (u64)(uintptr_t)task_entry;
    stk[-2] = 0x002;
    stk[-3] = 0;
    stk[-4] = 0;
    stk[-5] = 0;
    stk[-6] = 0;
    stk[-7] = 0;
    stk[-8] = 0;
    return (u64)(uintptr_t)&stk[-8];
#endif
}

struct task *task_create_kernel(const char *name, void (*fn)(void *), void *arg, u8 priority)
{
    struct task *t = task_alloc(name, priority);
    if (!t) return NULL;
    t->kstack_base = (u64)(uintptr_t)kmalloc(KERNEL_STACK_SIZE);
    if (!t->kstack_base) { kfree(t); return NULL; }
    t->kstack_size = KERNEL_STACK_SIZE;
    t->kstack_top = t->kstack_base + KERNEL_STACK_SIZE;
    t->entry = fn;
    t->arg = arg;
    t->is_user = 0;
#if defined(__aarch64__)
    t->cr3 = 0;   /* TTBR1 is shared; kernel tasks keep the current TTBR0. */
#else
    t->cr3 = vmm_kernel_pml4();
#endif
    t->ctx_rsp = prepare_kernel_stack(t);
    task_link(t);
    return t;
}

struct task *task_create_user(const char *name, u64 cr3, u64 entry, u64 user_stack, u8 priority)
{
    struct task *t = task_alloc(name, priority);
    if (!t) return NULL;
    t->kstack_base = (u64)(uintptr_t)kmalloc(KERNEL_STACK_SIZE);
    if (!t->kstack_base) { kfree(t); return NULL; }
    t->kstack_size = KERNEL_STACK_SIZE;
    t->kstack_top = t->kstack_base + KERNEL_STACK_SIZE;
    t->cr3 = cr3;
    t->is_user = 1;
    t->user_entry = entry;
    t->user_stack = user_stack;
    extern void user_entry_trampoline(void);
#if defined(__aarch64__)
    u64 top = t->kstack_top & ~0xFULL;
    u64 *frame = (u64 *)(uintptr_t)(top - 96);
    memset(frame, 0, 96);
    frame[11] = (u64)(uintptr_t)user_entry_trampoline;
    t->ctx_rsp = top - 96;
#elif defined(__i386__)
    u32 top = (u32)t->kstack_top & ~0xFu;
    u32 *stk = (u32 *)top;
    stk[-1] = (u32)(uintptr_t)user_entry_trampoline;
    stk[-2] = 0x202;
    stk[-3] = 0; stk[-4] = 0; stk[-5] = 0; stk[-6] = 0;
    t->ctx_rsp = (u64)(uintptr_t)&stk[-6];
#else
    u64 top = t->kstack_top & ~0xFULL;
    u64 sp = top - 8;
    u64 *stk = (u64 *)sp;
    stk[-1] = (u64)(uintptr_t)user_entry_trampoline;
    stk[-2] = 0x002;
    for (int i = 3; i <= 8; i++) stk[-i] = 0;
    t->ctx_rsp = (u64)(uintptr_t)&stk[-8];
#endif
    task_link(t);
    return t;
}

void sched_init(void)
{
    memset(&g_boot_task, 0, sizeof(g_boot_task));
    g_boot_task.pid = 0;
    strcpy(g_boot_task.name, "bootstrap");
    g_boot_task.state = TASK_RUNNING;
    g_boot_task.priority = BOOT_TASK_PRIORITY;
    g_boot_task.cr3 = vmm_kernel_pml4();
    g_boot_task.kstack_top = g_boot_task.kstack_base;
    current = &g_boot_task;
    g_tasks = &g_boot_task;
    g_task_count = 1;

    g_idle_task = task_create_kernel("idle", idle_entry, NULL, 31);
    if (!g_idle_task) PANIC("cannot create idle task");
    kprintf("[sched] priority scheduler online, idle pid %llu\n",
            (unsigned long long)g_idle_task->pid);
}

static struct task *pick_next(void)
{
    struct task *best = NULL;
    for (struct task *t = g_tasks; t; t = t->next_all) {
        if (t->state != TASK_READY) continue;
        if (!best || t->priority < best->priority ||
            (t->priority == best->priority && t->pid < best->pid))
            best = t;
    }
    return best;
}

void schedule(void)
{
    irq_flags_t flags = irq_save();
    if (!g_sched_active) { irq_restore(flags); return; }

    struct task *prev = current;
    struct task *next = pick_next();
    if (!next) next = g_idle_task;
    if (!next || next == prev) { irq_restore(flags); return; }

    if (prev->state == TASK_RUNNING) prev->state = TASK_READY;
    next->state = TASK_RUNNING;
    current = next;
    tss_set_rsp0(next->kstack_top);
#if defined(__x86_64__)
    syscall_set_kstack(next->kstack_top);
    {
        u32 lo = (u32)next->fs_base, hi = (u32)(next->fs_base >> 32);
        __asm__ volatile ("wrmsr" :: "c"(0xC0000100), "a"(lo), "d"(hi));
    }
#endif
    if (next->cr3 && next->cr3 != prev->cr3)
        vmm_switch(next->cr3);

    context_switch(&prev->ctx_rsp, next->ctx_rsp);
    irq_restore(flags);
}

void sched_tick(void)
{
    g_ticks++;
    if (!g_sched_active) return;
    struct task *t = g_tasks;
    while (t) {
        if (t->state == TASK_SLEEPING && t->wake_tick && g_ticks >= t->wake_tick) {
            t->state = TASK_READY;
            t->wake_tick = 0;
        }
        t = t->next_all;
    }
    if (current == g_idle_task) {
        if (pick_next()) schedule();
        return;
    }
    if (current) {
        if (current->timeslice > 0) current->timeslice--;
        if (current->timeslice == 0) {
            current->timeslice = current->default_slice;
            schedule();
        }
    }
}

void task_yield(void)
{
    current->state = TASK_READY;
    current->timeslice = current->default_slice;
    schedule();
}

void task_sleep_ticks(u64 ticks)
{
    if (!ticks) { task_yield(); return; }
    irq_disable();
    current->wake_tick = g_ticks + ticks;
    current->state = TASK_SLEEPING;
    schedule();
    irq_enable();
}

void task_sleep_ms(u64 ms)
{
    u64 t = (ms * 100 + 999) / 1000;
    task_sleep_ticks(t ? t : 1);
}

void task_exit(int code)
{
    irq_disable();
    current->exit_code = code;
    current->state = TASK_ZOMBIE;
    schedule();
    PANIC("zombie task %s resumed", current->name);
}

void sched_start(void)
{
    g_boot_task.state = TASK_BLOCKED;
    g_sched_active = 1;
    irq_enable();
    schedule();
    for (;;) arch_idle();
}

struct task *task_find_pid(u64 pid)
{
    for (struct task *t = g_tasks; t; t = t->next_all)
        if (t->pid == pid) return t;
    return NULL;
}

struct task *task_next_child(struct task *parent, struct task *prev)
{
    int seen = prev ? 0 : 1;
    for (struct task *t = g_tasks; t; t = t->next_all) {
        if (t->parent != parent) continue;
        if (seen) return t;
        if (t == prev) seen = 1;
    }
    return NULL;
}

u64 task_count(void) { return g_task_count; }

struct task *task_at(u32 index)
{
    struct task *t = g_tasks;
    while (t && index--) t = t->next_all;
    return t;
}

const char *task_state_name(u8 state)
{
    switch (state) {
    case TASK_READY: return "READY";
    case TASK_RUNNING: return "RUN";
    case TASK_BLOCKED: return "BLOCK";
    case TASK_SLEEPING: return "SLEEP";
    case TASK_ZOMBIE: return "ZOMBIE";
    default: return "FREE";
    }
}
void task_reap_zombies(void)
{
    irq_flags_t f = irq_save();
    spin_lock(&sched_lock);
    struct task **pp = &g_tasks;
    while (*pp) {
        struct task *t = *pp;
        if (t != current && t != &g_boot_task && t != g_idle_task &&
            t->state == TASK_ZOMBIE) {
            *pp = t->next_all;
            if (g_task_count) g_task_count--;
            if (t->is_user && t->cr3 && t->cr3 != vmm_kernel_pml4())
                vmm_destroy_address_space(t->cr3);
            if (t->kstack_base) kfree((void *)(uintptr_t)t->kstack_base);
            kfree(t);
            continue;
        }
        pp = &t->next_all;
    }
    spin_unlock(&sched_lock);
    irq_restore(f);
}

#if defined(__aarch64__)
static void user_entry_trampoline(void)
{
    irq_disable();
    vfs_fd_init_stdio();
    struct task *t = current;
    arm64_user_enter(t->user_entry, t->user_stack);
    __builtin_unreachable();
}
#elif defined(__i386__)
static void user_entry_trampoline(void)
{
    irq_disable();
    vfs_fd_init_stdio();
    struct task *t = current;
    u32 sp = (u32)t->user_stack;
    u32 ip = (u32)t->user_entry;
    __asm__ volatile (
        "movw $0x1B, %%ax\n"
        "movw %%ax, %%ds\n"
        "movw %%ax, %%es\n"
        "movl %[sp], %%eax\n"
        "movl %%eax, %%esp\n"
        "pushl $0x1B\n"
        "pushl %%eax\n"
        "pushl $0x202\n"
        "pushl $0x23\n"
        "pushl %[ip]\n"
        "iret\n"
        :: [sp] "r"(sp), [ip] "r"(ip) : "eax", "memory");
    __builtin_unreachable();
}
#else
static void user_entry_trampoline(void)
{
    irq_disable();
    vfs_fd_init_stdio();
    struct task *t = current;
    u64 sp = t->user_stack;
    u64 ip = t->user_entry;
    __asm__ volatile (
        "movw $0x1B, %%ax\n"
        "movw %%ax, %%ds\n"
        "movw %%ax, %%es\n"
        "movq %[sp], %%rsp\n"
        "pushq $0x1B\n"
        "pushq %[sp]\n"
        "pushq $0x202\n"
        "pushq $0x23\n"
        "pushq %[ip]\n"
        "iretq\n"
        :: [sp] "r"(sp), [ip] "r"(ip) : "rax", "memory");
    __builtin_unreachable();
}
#endif

void sched_dump(void)
{
    kprintf("PID  STATE    PRI  NAME              USER\n");
    for (struct task *t = g_tasks; t; t = t->next_all) {
        static const char *st[] = { "free", "ready", "run", "block", "sleep", "zombie" };
        kprintf("%3llu  %-7s  %2u   %-16s  %d\n",
                (unsigned long long)t->pid, st[t->state & 7],
                t->priority, t->name, t->is_user);
    }
}
