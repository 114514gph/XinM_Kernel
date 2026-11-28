#ifndef XINM_FAT32_H
#define XINM_FAT32_H
#include "types.h"
struct block_device;
int fat32_mount(struct block_device *blk, const char *path);
#endif
