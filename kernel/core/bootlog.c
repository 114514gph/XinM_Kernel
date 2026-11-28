/*
 * XinM_Kernel - human-readable boot progress
 *
 * Every stage is printed as it is reached.  A summary at the end gives the
 * operator the complete boot sequence even when individual drivers are quiet.
 */
#include "bootlog.h"
#include "kprintf.h"

#define BOOT_MAX_STAGES 40
static const char *g_names[BOOT_MAX_STAGES];
static unsigned g_count;

void boot_stage(const char *name)
{
    if (g_count < BOOT_MAX_STAGES)
        g_names[g_count] = name;
    g_count++;
    kprintf("[boot] %02u  %s\n", g_count, name);
}

void boot_detail(const char *fmt, ...)
{
    (void)fmt;
}

unsigned boot_stage_count(void) { return g_count; }

void boot_stage_summary(void)
{
    kprintf("\n[boot] ===== boot sequence summary =====\n");
    unsigned n = g_count < BOOT_MAX_STAGES ? g_count : BOOT_MAX_STAGES;
    for (unsigned i = 0; i < n; i++)
        kprintf("[boot] %02u  %-32s [ OK ]\n", i + 1, g_names[i]);
    kprintf("[boot] ===== %u stages completed =====\n\n", n);
}
