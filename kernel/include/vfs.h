/*
 * XinM_Kernel - virtual filesystem
 */
#ifndef XINM_VFS_H
#define XINM_VFS_H

#include "types.h"

enum vfs_type {
    VFS_NONE = 0,
    VFS_FILE,
    VFS_DIR,
    VFS_CHAR,
    VFS_BLOCK,
    VFS_MOUNT
};

#define VFS_MAX_NAME 64
#define VFS_MAX_MOUNTS 16

struct vfs_node;
struct file;

struct vfs_ops {
    int  (*open)(struct vfs_node *node, int flags);
    int  (*close)(struct vfs_node *node);
    ssize_t (*read)(struct vfs_node *node, void *buf, size_t len, u64 off);
    ssize_t (*write)(struct vfs_node *node, const void *buf, size_t len, u64 off);
    int  (*readdir)(struct vfs_node *node, u32 index, char *name, u64 *size, u8 *type);
    struct vfs_node *(*lookup)(struct vfs_node *node, const char *name);
    struct vfs_node *(*create)(struct vfs_node *dir, const char *name, u8 type);
    int  (*unlink)(struct vfs_node *dir, const char *name);
    int  (*ioctl)(struct vfs_node *node, u32 cmd, u64 arg);
};

struct vfs_node {
    char name[VFS_MAX_NAME];
    u8 type;
    u32 mode;
    u64 size;
    u32 refs;
    u32 ino;
    struct vfs_ops *ops;
    void *priv;
    struct vfs_node *parent;
    struct vfs_node *children;
    struct vfs_node *next;
    u64 mtime;
};

struct file {
    struct vfs_node *node;
    u64 offset;
    u32 flags;
    u32 refs;
};

struct mount {
    char path[VFS_MAX_NAME];
    struct vfs_node *root;
};

struct vfs_stat_info {
    char name[VFS_MAX_NAME];
    u64 size;
    u32 type;
    u32 mode;
    u32 ino;
    u32 nlink;
};

struct vfs_mount_info {
    char path[VFS_MAX_NAME];
    u32 index;
};

void vfs_init(void);
int  vfs_mount(const char *path, struct vfs_node *root);
struct vfs_node *vfs_root(void);
struct vfs_node *vfs_lookup_path(const char *path);
struct vfs_node *vfs_mkdir_path(const char *path);
int vfs_unlink_path(const char *path);
int vfs_stat_path(const char *path, struct vfs_stat_info *out);
u32 vfs_mount_count(void);
int vfs_mount_at(u32 index, struct vfs_mount_info *out);
struct file *vfs_open_path(const char *path, int flags);
void vfs_file_put(struct file *f);
ssize_t vfs_read(struct file *f, void *buf, size_t len);
ssize_t vfs_write(struct file *f, const void *buf, size_t len);
int  vfs_readdir(struct vfs_node *dir, u32 index, char *name, u64 *size, u8 *type);
struct vfs_node *vfs_add_child(struct vfs_node *parent, const char *name, u8 type,
                               struct vfs_ops *ops, void *priv);
void vfs_remove_child(struct vfs_node *parent, struct vfs_node *node);
struct vfs_node *vfs_find_child(struct vfs_node *dir, const char *name);

/* Current task's descriptor table */
int  vfs_fd_alloc(struct file *f);
struct file *vfs_fd_get(int fd);
int  vfs_fd_close(int fd);
void vfs_fd_init_stdio(void);

/* File-system drivers */
void ramfs_init(void);
void devfs_init(void);
struct vfs_node *devfs_root(void);
void vfs_set_root(struct vfs_node *root);

#endif
