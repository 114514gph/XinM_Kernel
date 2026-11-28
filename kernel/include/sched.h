/*
 * XinM_Kernel - task and scheduler interface
 */
#ifndef XINM_SCHED_H
#define XINM_SCHED_H

#include "types.h"

#define TASK_NAME_LEN  32
#define TASK_MAX_FDS   32

enum task_state {
    TASK_FREE = 0,
    TASK_READY,
    TASK_RUNNING,
    TASK_BLOCKED,
    TASK_SLEEPING,
    TASK_ZOMBIE
};

struct file;
struct task {
    u64 pid;
    char name[TASK_NAME_LEN];
    u8 state;
    u8 priority;          /* 0 highest, 31 lowest */
    u8 is_user;
    u8 on_cpu;
    u64 kstack_base;
    u64 kstack_size;
    u64 kstack_top;
    u64 ctx_rsp;
    u64 cr3;
    void (*entry)(void *arg);
    void *arg;
    u64 user_entry;
    u64 user_stack;
    u64 wake_tick;
    u32 timeslice;
    u32 default_slice;
    u32 flags;
    struct task *next_all;
    struct task *parent;
    int exit_code;
    int refcount;
    struct file *fds[TASK_MAX_FDS];
    u64 brk_start;
    u64 brk_end;
    u64 heap_top;
    u64 fs_base;
};

extern struct task *current;
extern volatile u64 g_ticks;

void  sched_init(void);
void  sched_start(void) NORETURN;
struct task *task_create_kernel(const char *name, void (*fn)(void *), void *arg, u8 priority);
struct task *task_create_user(const char *name, u64 cr3, u64 entry, u64 user_stack, u8 priority);
void  task_exit(int code) NORETURN;
void  task_yield(void);
void  task_sleep_ms(u64 ms);
void  task_sleep_ticks(u64 ticks);
void  schedule(void);
void  sched_tick(void);
void  sched_dump(void);
struct task *task_find_pid(u64 pid);
struct task *task_next_child(struct task *parent, struct task *prev);
u64   task_count(void);
struct task *task_at(u32 index);
const char *task_state_name(u8 state);
void  task_reap_zombies(void);

#endif
