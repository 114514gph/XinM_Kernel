/*
 * XinM_Kernel - in-memory RAM filesystem
 */
#include "vfs.h"
#include "mm.h"
#include "string.h"
#include "kprintf.h"

struct ramfs_data {
    u8 *data;
    u64 capacity;
};

static struct vfs_ops ramfs_file_ops;
static struct vfs_ops ramfs_dir_ops;

static ssize_t ramfs_read(struct vfs_node *n, void *buf, size_t len, u64 off)
{
    struct ramfs_data *d = (struct ramfs_data *)n->priv;
    if (!d || off >= n->size) return 0;
    u64 avail = n->size - off;
    if (len > avail) len = avail;
    memcpy(buf, d->data + off, len);
    return (ssize_t)len;
}

static ssize_t ramfs_write(struct vfs_node *n, const void *buf, size_t len, u64 off)
{
    struct ramfs_data *d = (struct ramfs_data *)n->priv;
    if (!d) return -1;
    u64 need = off + len;
    if (need > d->capacity) {
        u64 cap = d->capacity ? d->capacity : 64;
        while (cap < need) cap <<= 1;
        u8 *nd = krealloc(d->data, (size_t)cap);
        if (!nd) return -1;
        d->data = nd;
        d->capacity = cap;
    }
    memcpy(d->data + off, buf, len);
    if (need > n->size) n->size = need;
    return (ssize_t)len;
}

static int ramfs_open(struct vfs_node *n, int flags)
{
    if ((flags & 0x200 /* O_TRUNC */) && n->type == VFS_FILE) {
        n->size = 0;
        struct ramfs_data *d = n->priv;
        if (d) d->capacity = 0;
    }
    return 0;
}

static int ramfs_readdir(struct vfs_node *n, u32 index, char *name, u64 *size, u8 *type)
{
    u32 i = 0;
    for (struct vfs_node *c = n->children; c; c = c->next) {
        if (i == index) {
            strcpy(name, c->name);
            if (size) *size = c->size;
            if (type) *type = c->type;
            return 0;
        }
        i++;
    }
    return -1;
}

static struct vfs_node *ramfs_lookup(struct vfs_node *dir, const char *name)
{
    return vfs_find_child(dir, name);
}

static struct vfs_node *ramfs_create(struct vfs_node *dir, const char *name, u8 type)
{
    if (!dir || dir->type != VFS_DIR || !name || !*name) return NULL;
    if (vfs_find_child(dir, name)) return NULL;
    struct ramfs_data *d = kzalloc(sizeof(*d));
    if (!d) return NULL;
    struct vfs_ops *ops = (type == VFS_DIR) ? &ramfs_dir_ops : &ramfs_file_ops;
    return vfs_add_child(dir, name, type, ops, d);
}

static int ramfs_unlink(struct vfs_node *dir, const char *name)
{
    struct vfs_node *n = vfs_find_child(dir, name);
    if (!n) return -1;
    struct ramfs_data *d = n->priv;
    if (d) { kfree(d->data); kfree(d); }
    vfs_remove_child(dir, n);
    kfree(n);
    return 0;
}

static struct vfs_node *make_node(const char *name, u8 type, u32 mode, void *priv)
{
    struct vfs_node *n = kzalloc(sizeof(*n));
    if (!n) return NULL;
    strncpy(n->name, name, VFS_MAX_NAME - 1);
    n->type = type;
    n->mode = mode;
    n->ops = (type == VFS_DIR) ? &ramfs_dir_ops : &ramfs_file_ops;
    n->priv = priv;
    n->refs = 1;
    return n;
}

static void add_file(struct vfs_node *dir, const char *name, const char *content)
{
    struct ramfs_data *d = kzalloc(sizeof(*d));
    struct vfs_node *n = make_node(name, VFS_FILE, 0644, d);
    if (!d || !n) return;
    n->next = dir->children;
    dir->children = n;
    n->parent = dir;
    if (content) {
        size_t len = strlen(content);
        ramfs_write(n, content, len, 0);
    }
}

void vfs_set_root(struct vfs_node *root);

void ramfs_init(void)
{
    ramfs_file_ops = (struct vfs_ops){
        .open = ramfs_open,
        .read = ramfs_read,
        .write = ramfs_write,
    };
    ramfs_dir_ops = (struct vfs_ops){
        .readdir = ramfs_readdir,
        .lookup = ramfs_lookup,
        .create = ramfs_create,
        .unlink = ramfs_unlink,
    };

    struct vfs_node *root = make_node("/", VFS_DIR, 0755, NULL);
    vfs_set_root(root);

    struct ramfs_data *dd = kzalloc(sizeof(*dd));
    struct vfs_node *dev = make_node("dev", VFS_DIR, 0755, dd);
    dev->parent = root;
    dev->next = root->children;
    root->children = dev;

    struct ramfs_data *td = kzalloc(sizeof(*td));
    struct vfs_node *tmp = make_node("tmp", VFS_DIR, 0777, td);
    tmp->parent = root;
    tmp->next = root->children;
    root->children = tmp;

    struct ramfs_data *ed = kzalloc(sizeof(*ed));
    struct vfs_node *etc = make_node("etc", VFS_DIR, 0755, ed);
    etc->parent = root;
    etc->next = root->children;
    root->children = etc;

    add_file(root, "hello.txt", "Hello from XinM_OS ramfs!\nGenerated at build time by the kernel.\n");
    add_file(etc, "motd", "Welcome to XinM_OS 0.2.0 (Nexus).\nA self-developed hybrid kernel.\n");
    add_file(etc, "version", "XinM_Kernel 0.1.0 / MengYou Studio\n");
}
