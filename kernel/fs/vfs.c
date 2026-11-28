/*
 * XinM_Kernel - VFS core, mounts, path walking, descriptor table
 */
#include "vfs.h"
#include "mm.h"
#include "string.h"
#include "kprintf.h"
#include "sched.h"

static struct vfs_node *g_root;
static struct mount g_mounts[VFS_MAX_MOUNTS];
static u32 g_mount_count;

static int path_prefix(const char *path, const char *prefix, const char **rest)
{
    size_t n = strlen(prefix);
    if (strncmp(path, prefix, n) != 0) return 0;
    if (path[n] == 0) { *rest = path + n; return 1; }
    if (path[n] == '/') { *rest = path + n + 1; return 1; }
    return 0;
}

static struct vfs_node *resolve_from(struct vfs_node *node, const char *path)
{
    if (!node) return NULL;
    while (*path) {
        while (*path == '/') path++;
        if (!*path) break;
        char comp[VFS_MAX_NAME];
        size_t i = 0;
        while (path[i] && path[i] != '/' && i < VFS_MAX_NAME - 1) {
            comp[i] = path[i];
            i++;
        }
        comp[i] = 0;
        if (node->type != VFS_DIR) return NULL;
        struct vfs_node *next = NULL;
        if (node->ops && node->ops->lookup)
            next = node->ops->lookup(node, comp);
        if (!next)
            next = vfs_find_child(node, comp);
        if (!next) return NULL;
        node = next;
        path += i;
    }
    return node;
}

struct vfs_node *vfs_mkdir_path(const char *path)
{
    if (!path || path[0] != '/') return NULL;
    struct vfs_node *existing = vfs_lookup_path(path);
    if (existing) return existing->type == VFS_DIR ? existing : NULL;
    char parent_path[VFS_MAX_NAME];
    const char *slash = strrchr(path, '/');
    if (!slash) return NULL;
    if (slash == path) strcpy(parent_path, "/");
    else {
        size_t n = (size_t)(slash - path);
        if (n >= VFS_MAX_NAME) return NULL;
        memcpy(parent_path, path, n);
        parent_path[n] = 0;
    }
    struct vfs_node *parent = vfs_lookup_path(parent_path);
    if (!parent || parent->type != VFS_DIR) return NULL;
    const char *name = slash + 1;
    if (!*name) return parent;
    if (!parent->ops || !parent->ops->create) return NULL;
    return parent->ops->create(parent, name, VFS_DIR);
}

int vfs_unlink_path(const char *path)
{
    if (!path || !*path) return -1;
    struct vfs_node *n = vfs_lookup_path(path);
    if (!n || !n->parent) return -1;
    struct vfs_node *parent = n->parent;
    if (!parent->ops || !parent->ops->unlink) return -1;
    return parent->ops->unlink(parent, n->name);
}

int vfs_stat_path(const char *path, struct vfs_stat_info *out)
{
    struct vfs_node *n = vfs_lookup_path(path);
    if (!n || !out) return -1;
    memset(out, 0, sizeof(*out));
    strncpy(out->name, n->name, VFS_MAX_NAME - 1);
    out->size = n->size;
    out->type = n->type;
    out->mode = n->mode;
    out->ino = n->ino;
    out->nlink = n->refs;
    return 0;
}

u32 vfs_mount_count(void) { return g_mount_count; }

int vfs_mount_at(u32 index, struct vfs_mount_info *out)
{
    if (index >= g_mount_count || !out) return -1;
    memset(out, 0, sizeof(*out));
    strncpy(out->path, g_mounts[index].path, VFS_MAX_NAME - 1);
    out->index = index;
    return 0;
}

struct vfs_node *vfs_lookup_path(const char *path)
{
    if (!path) return NULL;
    if (path[0] != '/') path = path; /* relative paths resolved by caller */
    const char *rest = path;
    struct vfs_node *start = g_root;
    size_t best = 0;
    for (u32 i = 0; i < g_mount_count; i++) {
        const char *r = NULL;
        if (path_prefix(path, g_mounts[i].path, &r)) {
            size_t len = strlen(g_mounts[i].path);
            if (len >= best) {
                best = len;
                start = g_mounts[i].root;
                rest = r;
            }
        }
    }
    if (!best) {
        rest = path;
        while (*rest == '/') rest++;
    }
    if (!*rest) return start;
    return resolve_from(start, rest);
}

int vfs_mount(const char *path, struct vfs_node *root)
{
    if (g_mount_count >= VFS_MAX_MOUNTS || !root) return -1;
    strncpy(g_mounts[g_mount_count].path, path, VFS_MAX_NAME - 1);
    g_mounts[g_mount_count].root = root;
    g_mount_count++;
    return 0;
}

struct vfs_node *vfs_root(void) { return g_root; }

void vfs_set_root(struct vfs_node *root) { g_root = root; }

void vfs_init(void)
{
    ramfs_init();
    devfs_init();
    vfs_mount("/dev", devfs_root());
    kprintf("[vfs] root mounted, %u mount points\n", g_mount_count);
}

struct vfs_node *vfs_add_child(struct vfs_node *parent, const char *name, u8 type,
                               struct vfs_ops *ops, void *priv)
{
    struct vfs_node *n = kzalloc(sizeof(struct vfs_node));
    if (!n) return NULL;
    strncpy(n->name, name, VFS_MAX_NAME - 1);
    n->type = type;
    n->ops = ops;
    n->priv = priv;
    n->parent = parent;
    n->refs = 1;
    n->ino = (u32)(uintptr_t)n;
    if (parent) {
        n->next = parent->children;
        parent->children = n;
    }
    return n;
}

void vfs_remove_child(struct vfs_node *parent, struct vfs_node *node)
{
    if (!parent) return;
    struct vfs_node **pp = &parent->children;
    while (*pp) {
        if (*pp == node) { *pp = node->next; return; }
        pp = &(*pp)->next;
    }
}

struct vfs_node *vfs_find_child(struct vfs_node *dir, const char *name)
{
    if (!dir) return NULL;
    for (struct vfs_node *c = dir->children; c; c = c->next)
        if (!strcmp(c->name, name)) return c;
    return NULL;
}

struct file *vfs_open_path(const char *path, int flags)
{
    struct vfs_node *n = vfs_lookup_path(path);
    if (!n && (flags & 0x40 /* O_CREAT */)) {
        const char *slash = strrchr(path, '/');
        if (!slash) return NULL;
        char dirpath[VFS_MAX_NAME];
        size_t nlen = (size_t)(slash - path);
        if (nlen >= sizeof(dirpath)) return NULL;
        memcpy(dirpath, path, nlen);
        dirpath[nlen] = 0;
        if (!nlen) strcpy(dirpath, "/");
        struct vfs_node *dir = vfs_lookup_path(dirpath);
        if (!dir || !dir->ops || !dir->ops->create) return NULL;
        n = dir->ops->create(dir, slash + 1, VFS_FILE);
        if (!n) return NULL;
    }
    if (!n) return NULL;
    if (n->ops && n->ops->open) {
        int r = n->ops->open(n, flags);
        if (r < 0) return NULL;
    }
    struct file *f = kzalloc(sizeof(struct file));
    if (!f) return NULL;
    f->node = n;
    f->offset = 0;
    f->flags = (u32)flags;
    f->refs = 1;
    n->refs++;
    return f;
}

void vfs_file_put(struct file *f)
{
    if (!f) return;
    if (f->node) {
        if (f->node->ops && f->node->ops->close) f->node->ops->close(f->node);
        if (f->node->refs) f->node->refs--;
    }
    kfree(f);
}

ssize_t vfs_read(struct file *f, void *buf, size_t len)
{
    if (!f || !f->node || !f->node->ops || !f->node->ops->read) return -1;
    ssize_t n = f->node->ops->read(f->node, buf, len, f->offset);
    if (n > 0) f->offset += (u64)n;
    return n;
}

ssize_t vfs_write(struct file *f, const void *buf, size_t len)
{
    if (!f || !f->node || !f->node->ops || !f->node->ops->write) return -1;
    ssize_t n = f->node->ops->write(f->node, buf, len, f->offset);
    if (n > 0) {
        f->offset += (u64)n;
        if (f->offset > f->node->size) f->node->size = f->offset;
    }
    return n;
}

int vfs_readdir(struct vfs_node *dir, u32 index, char *name, u64 *size, u8 *type)
{
    if (!dir || dir->type != VFS_DIR) return -1;
    if (dir->ops && dir->ops->readdir)
        return dir->ops->readdir(dir, index, name, size, type);
    u32 i = 0;
    for (struct vfs_node *c = dir->children; c; c = c->next) {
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

int vfs_fd_alloc(struct file *f)
{
    if (!f) return -1;
    for (int i = 3; i < TASK_MAX_FDS; i++) {
        if (!current->fds[i]) { current->fds[i] = f; return i; }
    }
    return -1;
}

struct file *vfs_fd_get(int fd)
{
    if (fd < 0 || fd >= TASK_MAX_FDS) return NULL;
    return current->fds[fd];
}

int vfs_fd_close(int fd)
{
    if (fd < 0 || fd >= TASK_MAX_FDS) return -1;
    if (fd < 3) return 0;
    struct file *f = current->fds[fd];
    if (!f) return -1;
    current->fds[fd] = NULL;
    vfs_file_put(f);
    return 0;
}

void vfs_fd_init_stdio(void)
{
    /* /dev/console is resolved lazily once devfs has been mounted. */
    struct vfs_node *con = vfs_lookup_path("/dev/console");
    if (!con) return;
    for (int i = 0; i < 3; i++) {
        struct file *f = kzalloc(sizeof(struct file));
        if (!f) return;
        f->node = con;
        f->refs = 1;
        f->flags = (i == 0) ? 0 : 1;
        current->fds[i] = f;
    }
}
