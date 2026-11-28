#ifndef XINM_ELFUSER_H
#define XINM_ELFUSER_H
#include "types.h"
#include "sched.h"
int elf_load_user_image(const void *image, size_t size, struct task **out_task);
#endif
