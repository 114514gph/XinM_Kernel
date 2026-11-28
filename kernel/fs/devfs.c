/*
 * XinM_Kernel - device filesystem
 */
#include "vfs.h"
#include "mm.h"
#include "string.h"
#include "kprintf.h"
#include "console.h"
#include "boot.h"
#include "timer.h"

static struct vfs_node *g_dev_root;

static ssize_t dev_console_read(struct vfs_node *n, void *buf, size_t len, u64 off)
{
    (void)n; (void)off;
    char *p = (char *)buf;
    size_t got = 0;
    while (got < len) {
        int c = console_poll_char();
        if (c < 0) break;
        p[got++] = (char)c;
        if (c == '\n') break;
    }
    return (ssize_t)got;
}

static ssize_t dev_console_write(struct vfs_node *n, const void *buf, size_t len, u64 off)
{
    (void)n; (void)off;
    const char *p = (const char *)buf;
    for (size_t i = 0; i < len; i++) console_putc(p[i]);
    return (ssize_t)len;
}

static ssize_t null_read(struct vfs_node *n, void *buf, size_t len, u64 off)
{
    (void)n; (void)buf; (void)len; (void)off;
    return 0;
}

static ssize_t null_write(struct vfs_node *n, const void *buf, size_t len, u64 off)
{
    (void)n; (void)buf; (void)off;
    return (ssize_t)len;
}

static ssize_t zero_read(struct vfs_node *n, void *buf, size_t len, u64 off)
{
    (void)n; (void)off;
    memset(buf, 0, len);
    return (ssize_t)len;
}

static int fb_ioctl(struct vfs_node *n, u32 cmd, u64 arg)
{
    (void)n;
    if (cmd == 0x4600 && arg) {
        struct xinm_fb_info {
            u64 phys, virt;
            u32 width, height, pitch, bpp, format;
        } *info = (void *)arg;
        memset(info, 0, sizeof(*info));
        info->phys = g_boot_info->fb_phys;
        info->virt = g_boot_info->fb_virt;
        info->width = console_fb_width();
        info->height = console_fb_height();
        info->pitch = console_fb_pitch();
        info->bpp = 32;
        info->format = g_boot_info->fb_format;
        return 0;
    }
    return -1;
}

static struct vfs_ops console_ops = { .read = dev_console_read, .write = dev_console_write };
static struct vfs_ops null_ops = { .read = null_read, .write = null_write };
static struct vfs_ops zero_ops = { .read = zero_read, .write = null_write };
static struct vfs_ops fb_ops = { .ioctl = fb_ioctl };

static struct vfs_node *mknod(const char *name, u8 type, struct vfs_ops *ops)
{
    struct vfs_node *n = kzalloc(sizeof(*n));
    if (!n) return NULL;
    strncpy(n->name, name, VFS_MAX_NAME - 1);
    n->type = type;
    n->mode = 0666;
    n->ops = ops;
    n->refs = 1;
    n->next = g_dev_root->children;
    g_dev_root->children = n;
    n->parent = g_dev_root;
    return n;
}

void devfs_init(void)
{
    g_dev_root = kzalloc(sizeof(struct vfs_node));
    if (!g_dev_root) return;
    strcpy(g_dev_root->name, "/dev");
    g_dev_root->type = VFS_DIR;
    g_dev_root->mode = 0755;
    g_dev_root->refs = 1;

    mknod("console", VFS_CHAR, &console_ops);
    mknod("tty0", VFS_CHAR, &console_ops);
    mknod("null", VFS_CHAR, &null_ops);
    mknod("zero", VFS_CHAR, &zero_ops);
    mknod("fb0", VFS_CHAR, &fb_ops);
}

struct vfs_node *devfs_root(void) { return g_dev_root; }
