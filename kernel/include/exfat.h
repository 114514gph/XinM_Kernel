/* XinM_Kernel - exFAT data filesystem */
#ifndef XINM_EXFAT_H
#define XINM_EXFAT_H

struct block_device;
int exfat_mount(struct block_device *blk, const char *path);

#endif
