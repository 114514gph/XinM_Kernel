/* XinM_Kernel - block device layer */
#ifndef XINM_BLOCK_H
#define XINM_BLOCK_H

#include "types.h"

struct block_device {
    char name[16];
    u32 block_size;
    u64 block_count;
    int (*read)(struct block_device *dev, u64 lba, u32 count, void *buf);
    int (*write)(struct block_device *dev, u64 lba, u32 count, const void *buf);
    void *priv;
    struct block_device *next;
};

void blk_init(void);
int  blk_register(struct block_device *dev);
struct block_device *blk_get(const char *name);
struct block_device *blk_first(void);
int  blk_read(struct block_device *dev, u64 lba, u32 count, void *buf);
int  blk_write(struct block_device *dev, u64 lba, u32 count, const void *buf);

/* drivers */
void virtio_blk_init(void);
void virtio_mmio_init(void);

#endif
