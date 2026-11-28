/* XinM_Kernel - boot progress log */
#ifndef XINM_BOOTLOG_H
#define XINM_BOOTLOG_H

void boot_stage(const char *name);
void boot_detail(const char *fmt, ...);
void boot_stage_summary(void);
unsigned boot_stage_count(void);

#endif
