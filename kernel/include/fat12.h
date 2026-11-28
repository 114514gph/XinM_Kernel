#ifndef XINM_FAT12_H
#define XINM_FAT12_H
#include "block.h"
int fat12_mount(struct block_device *blk, const char *path);
#endif
