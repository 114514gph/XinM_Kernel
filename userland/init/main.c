/*
 * XinM_OS userland - init and multi-personality shell
 *
 * The shell is deliberately implemented without libc.  Commands are mapped
 * to real XinM syscalls; unsupported options fail loudly instead of pretending
 * to succeed.
 */
#include "usys.h"
#include "lib.h"

#define PATH_MAX 256
#define LINE_MAX 256
#define HIST_MAX 16
#define IO_BUF  1024

static char cwd[PATH_MAX] = "/";
static char line[LINE_MAX];
static char hist[HIST_MAX][LINE_MAX];
static int hist_count;
static int shell_mode; /* 0 native, 1 bash, 2 cmd, 3 powershell */

static const char *prompt_text(void)
{
    switch (shell_mode) {
    case 1: return "bash$ ";
    case 2: return "C:\\XinM> ";
    case 3: return "PS /home> ";
    default: return "XinM> ";
    }
}

static char *skip_spaces(char *p)
{
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

static void trim_right(char *p)
{
    size_t n = strlen(p);
    while (n && (p[n - 1] == ' ' || p[n - 1] == '\t')) p[--n] = 0;
}

static int ci_equal(const char *a, const char *b) { return strcasecmp(a, b) == 0; }

static void err(const char *cmd, const char *msg)
{
    puts(cmd); puts(": "); puts(msg); putc('\n');
}

static void normalize_path(const char *in, char *out)
{
    char full[PATH_MAX * 2];
    if (!in || !*in) in = cwd;
    if (in[0] == '/') {
        strncpy(full, in, sizeof(full) - 1);
        full[sizeof(full) - 1] = 0;
    } else {
        strncpy(full, cwd, sizeof(full) - 1);
        full[sizeof(full) - 1] = 0;
        if (strcmp(full, "/")) strcat(full, "/");
        strncat(full, in, sizeof(full) - strlen(full) - 1);
    }

    char comps[32][64];
    int depth = 0;
    const char *p = full;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        char comp[64];
        int n = 0;
        while (*p && *p != '/' && n < 63) comp[n++] = *p++;
        comp[n] = 0;
        if (!strcmp(comp, ".")) continue;
        if (!strcmp(comp, "..")) {
            if (depth > 0) depth--;
            continue;
        }
        if (depth < 32) {
            strncpy(comps[depth], comp, 63);
            comps[depth][63] = 0;
            depth++;
        }
    }
    out[0] = '/'; out[1] = 0;
    for (int i = 0; i < depth; i++) {
        if (i) strcat(out, "/");
        strncat(out, comps[i], PATH_MAX - strlen(out) - 1);
    }
}

static void path_join(const char *dir, const char *name, char *out, size_t outsz)
{
    strncpy(out, dir, outsz - 1);
    out[outsz - 1] = 0;
    if (strcmp(out, "/")) strncat(out, "/", outsz - strlen(out) - 1);
    strncat(out, name, outsz - strlen(out) - 1);
}

static char *one_arg(char *args, char *out, size_t outsz)
{
    args = skip_spaces(args);
    if (*args == '"' || *args == '\'') {
        char q = *args++;
        size_t n = 0;
        while (*args && *args != q && n + 1 < outsz) out[n++] = *args++;
        if (*args == q) args++;
        out[n] = 0;
    } else {
        size_t n = 0;
        while (*args && *args != ' ' && *args != '\t' && n + 1 < outsz)
            out[n++] = *args++;
        out[n] = 0;
    }
    return skip_spaces(args);
}

static int cmd_stat(const char *path, struct xinm_stat *st)
{
    char full[PATH_MAX];
    normalize_path(path, full);
    return (int)sys_stat(full, st);
}

static void type_name(u32 type, char *out)
{
    switch (type) {
    case 1: strcpy(out, "file"); break;
    case 2: strcpy(out, "dir"); break;
    case 3: strcpy(out, "char"); break;
    case 4: strcpy(out, "block"); break;
    default: strcpy(out, "unknown"); break;
    }
}

static void list_dir(const char *arg, int long_fmt)
{
    char full[PATH_MAX];
    normalize_path(arg, full);
    struct xinm_stat st;
    if (sys_stat(full, &st) < 0) { err("ls", "no such directory"); return; }
    if (st.type != 2) { err("ls", "not a directory"); return; }

    struct xinm_dirent de;
    int count = 0;
    for (int i = 0;; i++) {
        if (sys_readdir(full, i, &de) < 0) break;
        count++;
        if (long_fmt) {
            if (de.type == 2) puts("d "); else puts("- ");
            putdec(de.size); puts("  ");
        } else {
            if (de.type == 2) putc('d'); else putc('-');
            putc(' ');
        }
        puts(de.name); putc('\n');
    }
    if (!count) puts("(empty)\n");
}

static void cat_file(const char *arg)
{
    char full[PATH_MAX];
    normalize_path(arg, full);
    struct xinm_stat st;
    if (sys_stat(full, &st) < 0) { err("cat", "no such file"); return; }
    if (st.type == 2) { err("cat", "is a directory"); return; }
    int fd = sys_open(full, 0);
    if (fd < 0) { err("cat", "cannot open"); return; }
    char buf[512];
    long n;
    while ((n = sys_read(fd, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = 0;
        puts(buf);
    }
    sys_close(fd);
}

static void do_cd(char *args)
{
    char arg[PATH_MAX];
    one_arg(args, arg, sizeof(arg));
    char full[PATH_MAX];
    normalize_path(arg[0] ? arg : "/", full);
    struct xinm_stat st;
    if (sys_stat(full, &st) < 0) { err("cd", "no such directory"); return; }
    if (st.type != 2) { err("cd", "not a directory"); return; }
    strncpy(cwd, full, sizeof(cwd) - 1);
    cwd[sizeof(cwd) - 1] = 0;
}

static void do_mkdir(char *args)
{
    char arg[PATH_MAX], full[PATH_MAX];
    one_arg(args, arg, sizeof(arg));
    if (!arg[0]) { err("mkdir", "missing path"); return; }
    normalize_path(arg, full);
    if (sys_mkdir(full) < 0) err("mkdir", "failed (parent or filesystem does not support create)");
}

static void do_touch(char *args)
{
    char arg[PATH_MAX], full[PATH_MAX];
    one_arg(args, arg, sizeof(arg));
    if (!arg[0]) { err("touch", "missing path"); return; }
    normalize_path(arg, full);
    int fd = sys_open(full, XINM_O_CREAT | 1);
    if (fd < 0) { err("touch", "cannot create"); return; }
    sys_close(fd);
}

static void do_write(char *args, int append)
{
    char arg[PATH_MAX], full[PATH_MAX];
    args = one_arg(args, arg, sizeof(arg));
    if (!arg[0]) { err(append ? "append" : "write", "missing path"); return; }
    normalize_path(arg, full);
    int flags = XINM_O_CREAT | 1;
    if (!append) flags |= XINM_O_TRUNC;
    int fd = sys_open(full, flags);
    if (fd < 0) { err(append ? "append" : "write", "cannot open"); return; }
    if (append) sys_lseek(fd, 0, 2);
    size_t len = strlen(args);
    if (len) sys_write(fd, args, len);
    sys_close(fd);
}

static void do_rm(char *args)
{
    char arg[PATH_MAX], full[PATH_MAX];
    one_arg(args, arg, sizeof(arg));
    if (!arg[0]) { err("rm", "missing path"); return; }
    normalize_path(arg, full);
    if (sys_unlink(full) < 0) err("rm", "cannot remove (directory or read-only filesystem)");
}

static int copy_file(const char *src, const char *dst)
{
    char sfull[PATH_MAX], dfull[PATH_MAX];
    normalize_path(src, sfull);
    normalize_path(dst, dfull);
    struct xinm_stat st;
    if (sys_stat(sfull, &st) < 0) { err("cp", "source not found"); return -1; }
    if (st.type == 2) { err("cp", "source is a directory"); return -1; }
    int in = sys_open(sfull, 0);
    if (in < 0) { err("cp", "cannot open source"); return -1; }
    int out = sys_open(dfull, XINM_O_CREAT | XINM_O_TRUNC | 1);
    if (out < 0) { err("cp", "cannot create destination"); sys_close(in); return -1; }
    char buf[IO_BUF];
    long n;
    int ok = 0;
    while ((n = sys_read(in, buf, sizeof(buf))) > 0) {
        if (sys_write(out, buf, (size_t)n) != n) { ok = -1; break; }
    }
    sys_close(in); sys_close(out);
    return ok;
}

static void do_cp(char *args)
{
    char src[PATH_MAX], dst[PATH_MAX];
    args = one_arg(args, src, sizeof(src));
    one_arg(args, dst, sizeof(dst));
    if (!src[0] || !dst[0]) { err("cp", "usage: cp <src> <dst>"); return; }
    copy_file(src, dst);
}

static void do_mv(char *args)
{
    char src[PATH_MAX], dst[PATH_MAX];
    args = one_arg(args, src, sizeof(src));
    one_arg(args, dst, sizeof(dst));
    if (!src[0] || !dst[0]) { err("mv", "usage: mv <src> <dst>"); return; }
    if (copy_file(src, dst) == 0) {
        char full[PATH_MAX];
        normalize_path(src, full);
        if (sys_unlink(full) < 0) err("mv", "copied but could not remove source");
    }
}

static void do_stat(char *args)
{
    char arg[PATH_MAX], full[PATH_MAX], tn[16];
    one_arg(args, arg, sizeof(arg));
    if (!arg[0]) { err("stat", "missing path"); return; }
    normalize_path(arg, full);
    struct xinm_stat st;
    if (sys_stat(full, &st) < 0) { err("stat", "no such file"); return; }
    type_name(st.type, tn);
    puts("path : "); puts(full); putc('\n');
    puts("name : "); puts(st.name); putc('\n');
    puts("type : "); puts(tn); putc('\n');
    puts("size : "); putdec(st.size); puts(" bytes\n");
    puts("mode : "); puthexn(st.mode, 4); putc('\n');
    puts("ino  : "); putdec(st.ino); putc('\n');
}

static void tree_dir(const char *path, const char *prefix, int depth)
{
    if (depth > 4) return;
    struct xinm_dirent de;
    for (int i = 0;; i++) {
        if (sys_readdir(path, i, &de) < 0) break;
        puts(prefix);
        if (de.type == 2) putc('+'); else putc('-');
        putc(' '); puts(de.name);
        if (de.type == 1) { puts("  "); putdec(de.size); }
        putc('\n');
        if (de.type == 2 && depth < 4) {
            char child[PATH_MAX], next[PATH_MAX];
            path_join(path, de.name, child, sizeof(child));
            strncpy(next, prefix, sizeof(next) - 1);
            next[sizeof(next) - 1] = 0;
            strncat(next, "  ", sizeof(next) - strlen(next) - 1);
            tree_dir(child, next, depth + 1);
        }
    }
}

static void do_tree(char *args)
{
    char arg[PATH_MAX];
    one_arg(args, arg, sizeof(arg));
    if (!arg[0]) strcpy(arg, cwd);
    char full[PATH_MAX];
    normalize_path(arg, full);
    struct xinm_stat st;
    if (sys_stat(full, &st) < 0 || st.type != 2) { err("tree", "not a directory"); return; }
    puts(full); putc('\n');
    tree_dir(full, "", 0);
}

static void do_df(void)
{
    struct xinm_mount_info mi[16];
    long n = sys_mountinfo(mi, 16);
    puts("mount points:\n");
    for (long i = 0; i < n; i++) {
        puts("  "); puts(mi[i].path); putc('\n');
    }
    if (n <= 0) puts("  (none)\n");
}

static void task_state(u32 s, char *out)
{
    switch (s) {
    case 1: strcpy(out, "READY"); break;
    case 2: strcpy(out, "RUN"); break;
    case 3: strcpy(out, "BLOCK"); break;
    case 4: strcpy(out, "SLEEP"); break;
    case 5: strcpy(out, "ZOMBIE"); break;
    default: strcpy(out, "FREE"); break;
    }
}

static void do_ps(void)
{
    struct xinm_task_info ti[64];
    long n = sys_ps(ti, 64);
    if (n < 0) { err("ps", "query failed"); return; }
    puts(" PID  PPID  STATE  PRI  USER  NAME\n");
    for (long i = 0; i < n; i++) {
        char st[12];
        task_state(ti[i].state, st);
        putdec(ti[i].pid); puts("  ");
        putdec(ti[i].parent_pid); puts("  ");
        puts(st); puts("  ");
        putdec(ti[i].priority); puts("  ");
        puts(ti[i].is_user ? "yes" : "no"); puts("  ");
        puts(ti[i].name); putc('\n');
    }
}

static void do_lspci(void)
{
    struct xinm_pci_info pi[64];
    long n = sys_lspci(pi, 64);
    if (n < 0) { err("lspci", "query failed"); return; }
    for (long i = 0; i < n; i++) {
        puthexn(pi[i].bus, 2); putc(':'); puthexn(pi[i].slot, 2); putc('.');
        puthexn(pi[i].func, 1); puts("  ");
        puthexn(pi[i].vendor, 4); putc(':'); puthexn(pi[i].device, 4);
        puts("  class "); puthexn(pi[i].class_code, 2); putc(':');
        puthexn(pi[i].subclass, 2); puts("  irq "); putdec(pi[i].irq); putc('\n');
    }
    if (!n) puts("(no PCI devices on this architecture)\n");
}

static void do_uptime(void)
{
    unsigned long long ms = (unsigned long long)sys_gettime();
    unsigned long long sec = ms / 1000;
    unsigned long long d = sec / 86400, h = (sec / 3600) % 24;
    unsigned long long m = (sec / 60) % 60, s = sec % 60;
    puts("up "); putdec(d); puts("d "); putdec(h); puts("h ");
    putdec(m); puts("m "); putdec(s); puts("s\n");
}

static void do_date(void)
{
    puts("boot-relative time: ");
    do_uptime();
}

static void do_mmap(void)
{
    long addr = sys_mmap(0, 4096, 3);
    if (addr < 0) { err("mmap", "out of memory"); return; }
    puts("mapped 4096 bytes at "); puthex((unsigned long long)addr); putc('\n');
    *(volatile unsigned char *)addr = 0x5A;
    puts("write/read check: "); puthexn(*(volatile unsigned char *)addr, 2); putc('\n');
}

static void do_brk(void)
{
    long cur = sys_brk(0);
    puts("current brk: "); puthex((unsigned long long)cur); putc('\n');
}

static void do_echo(char *args)
{
    puts(args); putc('\n');
}

static void do_wc(char *args)
{
    char arg[PATH_MAX], full[PATH_MAX];
    one_arg(args, arg, sizeof(arg));
    if (!arg[0]) { err("wc", "missing file"); return; }
    normalize_path(arg, full);
    int fd = sys_open(full, 0);
    if (fd < 0) { err("wc", "cannot open"); return; }
    char buf[512];
    long n, bytes = 0, lines = 0;
    while ((n = sys_read(fd, buf, sizeof(buf))) > 0) {
        bytes += n;
        for (long i = 0; i < n; i++) if (buf[i] == '\n') lines++;
    }
    sys_close(fd);
    putdec(lines); puts(" lines "); putdec(bytes); puts(" bytes\n");
}

static void do_head(char *args)
{
    char arg[PATH_MAX], full[PATH_MAX];
    args = one_arg(args, arg, sizeof(arg));
    int want = 8;
    char num[32];
    args = one_arg(args, num, sizeof(num));
    if (num[0]) want = atoi(num);
    if (want < 1) want = 1;
    normalize_path(arg, full);
    int fd = sys_open(full, 0);
    if (fd < 0) { err("head", "cannot open"); return; }
    char buf[512];
    long n, lines = 0;
    while ((n = sys_read(fd, buf, sizeof(buf))) > 0) {
        for (long i = 0; i < n && lines < want; i++) {
            putc(buf[i]);
            if (buf[i] == '\n') lines++;
        }
        if (lines >= want) break;
    }
    sys_close(fd);
}

static int line_has(const char *line, size_t n, const char *pat)
{
    size_t pl = strlen(pat);
    if (!pl) return 1;
    for (size_t i = 0; i + pl <= n; i++) {
        size_t j = 0;
        while (j < pl && line[i + j] == pat[j]) j++;
        if (j == pl) return 1;
    }
    return 0;
}

static void do_grep(char *args)
{
    char pat[128], arg[PATH_MAX], full[PATH_MAX];
    args = one_arg(args, pat, sizeof(pat));
    one_arg(args, arg, sizeof(arg));
    if (!pat[0] || !arg[0]) { err("grep", "usage: grep <pattern> <file>"); return; }
    normalize_path(arg, full);
    int fd = sys_open(full, 0);
    if (fd < 0) { err("grep", "cannot open"); return; }
    char buf[IO_BUF];
    long n;
    while ((n = sys_read(fd, buf, sizeof(buf))) > 0) {
        long start = 0;
        for (long i = 0; i < n; i++) {
            if (buf[i] == '\n') {
                if (line_has(buf + start, (size_t)(i - start), pat)) {
                    for (long j = start; j <= i; j++) putc(buf[j]);
                }
                start = i + 1;
            }
        }
        if (start < n && line_has(buf + start, (size_t)(n - start), pat)) {
            for (long j = start; j < n; j++) putc(buf[j]);
            putc('\n');
        }
    }
    sys_close(fd);
}

static void find_dir(const char *path, const char *pattern, int depth)
{
    if (depth > 6) return;
    struct xinm_dirent de;
    for (int i = 0;; i++) {
        if (sys_readdir(path, i, &de) < 0) break;
        if (line_has(de.name, strlen(de.name), pattern)) {
            puts(path); if (strcmp(path, "/")) putc('/'); puts(de.name); putc('\n');
        }
        if (de.type == 2) {
            char child[PATH_MAX];
            path_join(path, de.name, child, sizeof(child));
            find_dir(child, pattern, depth + 1);
        }
    }
}

static void do_find(char *args)
{
    char arg[PATH_MAX], pat[128];
    args = one_arg(args, arg, sizeof(arg));
    one_arg(args, pat, sizeof(pat));
    if (!arg[0] || !pat[0]) { err("find", "usage: find <path> <name-part>"); return; }
    char full[PATH_MAX];
    normalize_path(arg, full);
    find_dir(full, pat, 1);
}

static void put_ip(unsigned int ip)
{
    putdec((ip >> 24) & 0xFF); putc('.');
    putdec((ip >> 16) & 0xFF); putc('.');
    putdec((ip >> 8) & 0xFF); putc('.');
    putdec(ip & 0xFF);
}

static void do_net(void)
{
    struct xinm_netinfo ni;
    if (sys_netinfo(&ni) < 0) { err("net", "query failed"); return; }
    puts("net: ");
    puts(ni.ready ? "up" : "down");
    puts(ni.dhcp ? " (DHCP)\n" : " (static)\n");
    puts("  mac     "); 
    for (int i = 0; i < 6; i++) {
        if (i) putc(':');
        puthexn(ni.mac[i], 2);
    }
    puts("\n  ip      "); put_ip(ni.ip); putc('\n');
    puts("  mask    "); put_ip(ni.mask); putc('\n');
    puts("  gateway "); put_ip(ni.gateway); putc('\n');
    puts("  dns     "); put_ip(ni.dns); putc('\n');
    puts("  rx/tx   "); putdec(ni.rx_packets); putc('/'); putdec(ni.tx_packets);
    puts(" packets, "); putdec(ni.rx_bytes); putc('/'); putdec(ni.tx_bytes); puts(" bytes\n");
    puts("  drop    "); putdec(ni.drop); putc('\n');
}

static void show_help(void)
{
    puts("XinM shell commands (case-insensitive; aliases included):\n");
    puts("  system  : help uname sysinfo free uptime date ps lspci fb cpu history clear reboot exit\n");
    puts("  files   : ls dir cd chdir pwd cat type mkdir md touch write append rm del cp copy mv move ren stat tree df vol mountinfo\n");
    puts("  search  : grep find wc head\n");
    puts("  process : sleep yield mmap brk shell\n");
    puts("  network : net\n");
    puts("  compat  : linux win x64test compat\n");
    puts("  aliases : cmd (dir/copy/move/del/ren/md/cls/type/ver), powershell (gci/gc/sc/rm/get-process...)\n");
    puts("  Use 'help' after switching shell mode: shell native|bash|cmd|powershell\n");
}

static void do_shell(char *args)
{
    char mode[32];
    one_arg(args, mode, sizeof(mode));
    if (!mode[0]) {
        puts("current shell: ");
        puts(shell_mode == 1 ? "bash" : shell_mode == 2 ? "cmd" : shell_mode == 3 ? "powershell" : "native");
        putc('\n'); return;
    }
    if (ci_equal(mode, "bash") || ci_equal(mode, "linux")) shell_mode = 1;
    else if (ci_equal(mode, "cmd")) shell_mode = 2;
    else if (ci_equal(mode, "powershell") || ci_equal(mode, "ps")) shell_mode = 3;
    else if (ci_equal(mode, "native") || ci_equal(mode, "xinm")) shell_mode = 0;
    else { err("shell", "unknown shell mode"); return; }
    puts("switched to "); puts(prompt_text()); putc('\n');
}


static void run_cmd(char *cmdline)
{
    char cmd[64];
    size_t n = 0;
    char *p = skip_spaces(cmdline);
    while (*p && *p != ' ' && *p != '\t' && n < sizeof(cmd) - 1) {
        cmd[n++] = tolower_c(*p++);
    }
    cmd[n] = 0;
    char *args = skip_spaces(p);
    trim_right(args);
    if (!cmd[0]) return;

    if (ci_equal(cmd, "help") || ci_equal(cmd, "get-help") || ci_equal(cmd, "get-command")) show_help();
    else if (ci_equal(cmd, "ls") || ci_equal(cmd, "dir") || ci_equal(cmd, "gci") || ci_equal(cmd, "get-childitem")) {
        int long_fmt = 0;
        if (!strncmp(args, "-l", 2)) { long_fmt = 1; args = skip_spaces(args + 2); }
        if (!strncmp(args, "-Path ", 6)) args = skip_spaces(args + 6);
        char arg[PATH_MAX];
        one_arg(args, arg, sizeof(arg));
        list_dir(arg[0] ? arg : cwd, long_fmt);
    }
    else if (ci_equal(cmd, "cd") || ci_equal(cmd, "chdir") || ci_equal(cmd, "set-location") || ci_equal(cmd, "sl")) do_cd(args);
    else if (ci_equal(cmd, "pwd") || ci_equal(cmd, "get-location") || ci_equal(cmd, "gl")) { puts(cwd); putc('\n'); }
    else if (ci_equal(cmd, "cat") || ci_equal(cmd, "type") || ci_equal(cmd, "gc") || ci_equal(cmd, "get-content")) {
        if (!strncmp(args, "-Path ", 6)) args = skip_spaces(args + 6);
        char arg[PATH_MAX]; one_arg(args, arg, sizeof(arg));
        if (arg[0]) cat_file(arg); else err("cat", "missing file");
    }
    else if (ci_equal(cmd, "mkdir") || ci_equal(cmd, "md")) do_mkdir(args);
    else if (ci_equal(cmd, "touch")) do_touch(args);
    else if (ci_equal(cmd, "write") || ci_equal(cmd, "set-content") || ci_equal(cmd, "sc")) do_write(args, 0);
    else if (ci_equal(cmd, "append") || ci_equal(cmd, "add-content")) do_write(args, 1);
    else if (ci_equal(cmd, "rm") || ci_equal(cmd, "del") || ci_equal(cmd, "erase") || ci_equal(cmd, "remove-item")) do_rm(args);
    else if (ci_equal(cmd, "cp") || ci_equal(cmd, "copy") || ci_equal(cmd, "copy-item")) do_cp(args);
    else if (ci_equal(cmd, "mv") || ci_equal(cmd, "move") || ci_equal(cmd, "ren") || ci_equal(cmd, "rename") || ci_equal(cmd, "move-item")) do_mv(args);
    else if (ci_equal(cmd, "stat")) do_stat(args);
    else if (ci_equal(cmd, "tree")) do_tree(args);
    else if (ci_equal(cmd, "df") || ci_equal(cmd, "vol") || ci_equal(cmd, "mountinfo")) do_df();
    else if (ci_equal(cmd, "ps") || ci_equal(cmd, "tasklist") || ci_equal(cmd, "get-process")) do_ps();
    else if (ci_equal(cmd, "lspci")) do_lspci();
    else if (ci_equal(cmd, "free") || ci_equal(cmd, "sysinfo") || ci_equal(cmd, "systeminfo")) {
        struct xinm_sysinfo si;
        if (sys_sysinfo(&si) < 0) err("sysinfo", "query failed");
        else {
            puts("memory total : "); putdec(si.mem_total_kb); puts(" KiB\n");
            puts("memory free  : "); putdec(si.mem_free_kb); puts(" KiB\n");
            puts("tasks        : "); putdec(si.tasks); putc('\n');
            puts("cpus         : "); putdec(si.cpus); putc('\n');
        }
    }
    else if (ci_equal(cmd, "uname") || ci_equal(cmd, "ver")) {
        struct xinm_utsname u;
        if (sys_uname(&u) < 0) err("uname", "query failed");
        else {
            puts("sysname : "); puts(u.sysname); putc('\n');
            puts("release : "); puts(u.release); putc('\n');
            puts("machine : "); puts(u.machine); putc('\n');
        }
    }
    else if (ci_equal(cmd, "uptime")) do_uptime();
    else if (ci_equal(cmd, "date") || ci_equal(cmd, "get-date")) do_date();
    else if (ci_equal(cmd, "mmap")) do_mmap();
    else if (ci_equal(cmd, "brk")) do_brk();
    else if (ci_equal(cmd, "echo") || ci_equal(cmd, "write-output") || ci_equal(cmd, "write-host")) do_echo(args);
    else if (ci_equal(cmd, "wc")) do_wc(args);
    else if (ci_equal(cmd, "head")) do_head(args);
    else if (ci_equal(cmd, "grep")) do_grep(args);
    else if (ci_equal(cmd, "find")) do_find(args);
    else if (ci_equal(cmd, "clear") || ci_equal(cmd, "cls") || ci_equal(cmd, "clear-host")) sys_clear();
    else if (ci_equal(cmd, "history") || ci_equal(cmd, "get-history")) {
        for (int i = 0; i < hist_count; i++) { putdec((unsigned long long)(i + 1)); puts("  "); puts(hist[i]); putc('\n'); }
    }
    else if (ci_equal(cmd, "shell")) do_shell(args);
    else if (ci_equal(cmd, "sleep") || ci_equal(cmd, "start-sleep")) {
        char nbuf[32]; one_arg(args, nbuf, sizeof(nbuf));
        int ms = atoi(nbuf); if (ms < 0) ms = 0;
        sys_sleep_ms(ms);
    }
    else if (ci_equal(cmd, "reboot") || ci_equal(cmd, "shutdown") || ci_equal(cmd, "poweroff")) {
        puts("rebooting...\n"); sys_reboot(0); err("reboot", "hardware reset not supported");
    }
    else if (ci_equal(cmd, "exit")) sys_exit(0);
    else if (ci_equal(cmd, "pause")) { puts("Press Enter to continue . . .\n"); char c; sys_read(0, &c, 1); }
    else if (ci_equal(cmd, "whoami")) puts("root\\xinm\n");
    else if (ci_equal(cmd, "set")) puts("(environment variables are not implemented yet)\n");
    else if (ci_equal(cmd, "test-path")) {
        char arg[PATH_MAX]; one_arg(args, arg, sizeof(arg)); struct xinm_stat st;
        puts(cmd_stat(arg, &st) == 0 ? "True\n" : "False\n");
    }
    else if (ci_equal(cmd, "linux")) {
        char path[PATH_MAX];
        one_arg(args, path, sizeof(path));
        if (!path[0]) { puts("linux: usage: linux <static-linux-elf> (try /bin/LXHELLO.BIN)\n"); return; }
        long pid = sys_call1(SYS_LINUX_SPAWN, (long)path);
        if (pid < 0) err("linux", "cannot load ELF");
        else { puts("linux process pid "); puthexn((unsigned long long)pid, 1); putc('\n'); }
    }
    else if (ci_equal(cmd, "win")) {
        char path[PATH_MAX];
        one_arg(args, path, sizeof(path));
        if (!path[0]) { puts("win: usage: win <pe32+-console-exe> (try /mnt/esp/bin/WINH.EXE)\n"); return; }
        long pid = sys_call1(SYS_WIN_SPAWN, (long)path);
        if (pid < 0) err("win", "cannot load PE");
        else { puts("win32 process pid "); puthexn((unsigned long long)pid, 1); putc('\n'); }
    }
    else if (ci_equal(cmd, "x64test")) {
        char path[PATH_MAX];
        one_arg(args, path, sizeof(path));
        if (!path[0]) strcpy(path, "/mnt/esp/bin/LXHELLO.BIN");
        long rc = sys_call1(SYS_X64TEST, (long)path);
        if (rc < 0) err("x64test", "emulation failed");
        else { puts("x64emu: program exited with "); puthexn((unsigned long long)rc, 1); putc('\n'); }
    }
    else if (ci_equal(cmd, "compat")) puts("compat: Linux x86_64 ABI + Win32 PE + x64emu BETA (x64emu only on i686/x64 build)\n");
    else if (ci_equal(cmd, "net")) do_net();
    else if (ci_equal(cmd, "kill")) err("kill", "process signal API not implemented");
    else {
        puts("unknown command: "); puts(cmd); puts(" (try 'help')\n");
    }
}

static int read_line(void)
{
    int n = 0;
    while (n < (int)sizeof(line) - 1) {
        char c;
        if (sys_read(0, &c, 1) != 1) continue;
        if (c == '\r') continue;
        if (c == '\n') { putc('\n'); break; }
        if (c == 8 || c == 127) {
            if (n > 0) { n--; puts("\b \b"); }
            continue;
        }
        line[n++] = c;
        putc(c);
    }
    line[n] = 0;
    return n;
}

static void add_history(const char *s)
{
    if (!*s) return;
    if (hist_count < HIST_MAX) {
        strncpy(hist[hist_count], s, LINE_MAX - 1);
        hist[hist_count][LINE_MAX - 1] = 0;
        hist_count++;
    } else {
        for (int i = 1; i < HIST_MAX; i++) strcpy(hist[i - 1], hist[i]);
        strncpy(hist[HIST_MAX - 1], s, LINE_MAX - 1);
    }
}

int main(unsigned long argc, char **argv)
{
    (void)argc; (void)argv;

    puts("\n============================================\n");
    puts("  XinM_OS userland / init (ring 3)\n");
    puts("  Copyright (c) 2026 MengYou Studio\n");
    puts("============================================\n\n");

    struct xinm_utsname u;
    sys_uname(&u);
    puts("Running on "); puts(u.sysname); puts(" ");
    puts(u.release); puts(" ("); puts(u.machine); puts("), pid ");
    putdec((unsigned long long)sys_getpid());
    puts("\n\n");

    puts("[demo] uname:\n");
    puts("sysname : "); puts(u.sysname); putc('\n');
    puts("release : "); puts(u.release); putc('\n');
    puts("machine : "); puts(u.machine); putc('\n');
    puts("\n[demo] ls /:\n");
    list_dir("/", 0);
    puts("\n[demo] cat /etc/motd:\n");
    cat_file("/etc/motd");
    puts("\n[demo] data volume:\n");
    list_dir("/mnt/data", 0);
    puts("\n[demo] sysinfo:\n");
    struct xinm_sysinfo si;
    if (sys_sysinfo(&si) == 0) {
        puts("memory total : "); putdec(si.mem_total_kb); puts(" KiB\n");
        puts("memory free  : "); putdec(si.mem_free_kb); puts(" KiB\n");
    }

    puts("\nType 'help' for commands. "); puts(prompt_text());
    for (;;) {
        int n = read_line();
        if (n) {
            add_history(line);
            run_cmd(line);
        }
        puts(prompt_text());
        sys_yield();
    }
    return 0;
}
