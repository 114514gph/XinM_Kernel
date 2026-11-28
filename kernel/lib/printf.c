/*
 * XinM_Kernel - formatted output
 */
#include "kprintf.h"
#include "console.h"
#include "string.h"
#include "irq.h"

typedef __builtin_va_list va_list;
#define va_start(v, l) __builtin_va_start(v, l)
#define va_end(v)      __builtin_va_end(v)
#define va_arg(v, t)   __builtin_va_arg(v, t)

static int fmt_uint(char *buf, u64 v, int base, int upper, int width, int zero, int left)
{
    char tmp[32];
    int n = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (v == 0) tmp[n++] = '0';
    while (v) { tmp[n++] = digits[v % (u64)base]; v /= (u64)base; }
    int out = 0;
    if (!left) {
        int pad = width - n;
        while (pad-- > 0) buf[out++] = zero ? '0' : ' ';
    }
    while (n--) buf[out++] = tmp[n];
    if (left) {
        int pad = width - out;
        while (pad-- > 0) buf[out++] = ' ';
    }
    return out;
}

static int fmt_int(char *buf, i64 v, int width, int zero, int left, int plus)
{
    int out = 0;
    char sign = 0;
    if (v < 0) { sign = '-'; v = -v; }
    else if (plus) sign = '+';
    if (!left && sign) buf[out++] = sign;
    int n = 0;
    char tmp[32];
    if (v == 0) tmp[n++] = '0';
    while (v) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    if (!left) {
        int pad = width - n - (sign ? 1 : 0);
        while (pad-- > 0) buf[out++] = zero ? '0' : ' ';
    }
    if (left && sign) buf[out++] = sign;
    while (n--) buf[out++] = tmp[n];
    if (left) {
        int pad = width - out;
        while (pad-- > 0) buf[out++] = ' ';
    }
    return out;
}

static int vfmt(char *buf, size_t size, const char *fmt, va_list ap)
{
    int out = 0;
    size_t cap = size ? size - 1 : 0;
#define PUT(ch) do { if ((size_t)out < cap) buf[out] = (ch); out++; } while (0)

    for (const char *p = fmt; *p; p++) {
        if (*p != '%') { PUT(*p); continue; }
        p++;
        if (*p == '%') { PUT('%'); continue; }

        int left = 0, zero = 0, plus = 0;
        while (*p == '-' || *p == '0' || *p == '+') {
            if (*p == '-') left = 1;
            if (*p == '0') zero = 1;
            if (*p == '+') plus = 1;
            p++;
        }
        int width = 0;
        while (*p >= '0' && *p <= '9') { width = width * 10 + (*p - '0'); p++; }
        int longs = 0;
        while (*p == 'l') { longs++; p++; }
        int half = 0;
        if (*p == 'z') { longs = 1; half = 1; p++; }

        char tmp[64];
        int n = 0;
        switch (*p) {
        case 'd': case 'i': {
            i64 v;
            if (longs >= 2) v = va_arg(ap, long long);
            else if (longs == 1) v = half ? (i64)va_arg(ap, size_t) : va_arg(ap, long);
            else v = va_arg(ap, int);
            n = fmt_int(tmp, v, width, zero, left, plus);
            break;
        }
        case 'u': case 'x': case 'X': {
            u64 v;
            if (longs >= 2) v = va_arg(ap, unsigned long long);
            else if (longs == 1) v = half ? (u64)va_arg(ap, size_t) : va_arg(ap, unsigned long);
            else v = va_arg(ap, unsigned int);
            n = fmt_uint(tmp, v, (*p == 'u') ? 10 : 16, *p == 'X', width, zero, left);
            break;
        }
        case 'p': {
            u64 v = va_arg(ap, unsigned long);
            tmp[n++] = '0'; tmp[n++] = 'x';
            char t2[32]; int m = 0;
            if (!v) t2[m++] = '0';
            while (v) { t2[m++] = "0123456789abcdef"[v & 0xF]; v >>= 4; }
            while (m--) tmp[n++] = t2[m];
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int len = (int)strlen(s);
            if (!left) {
                int pad = width - len;
                while (pad-- > 0) PUT(' ');
            }
            const char *q = s;
            while (*q) PUT(*q++);
            if (left) {
                int pad = width - len;
                while (pad-- > 0) PUT(' ');
            }
            continue;
        }
        case 'c': {
            char c = (char)va_arg(ap, int);
            PUT(c);
            continue;
        }
        default: PUT('%'); PUT(*p); continue;
        }
        for (int i = 0; i < n; i++) PUT(tmp[i]);
    }
#undef PUT
    if (size) buf[(size_t)out < size ? (size_t)out : size - 1] = 0;
    return out;
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vfmt(buf, size, fmt, ap);
    va_end(ap);
    return n;
}

void kvprintf(const char *fmt, __builtin_va_list ap)
{
    char buf[1024];
    vfmt(buf, sizeof(buf), fmt, ap);
    console_write(buf);
}

void kprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    kvprintf(fmt, ap);
    va_end(ap);
}

void kpanic(const char *fmt, ...)
{
    irq_disable();
    console_write("\n\n*** XINM KERNEL PANIC ***\n");
    va_list ap;
    va_start(ap, fmt);
    kvprintf(fmt, ap);
    va_end(ap);
    console_write("\nSystem halted.\n");
    arch_halt_forever();
}

void kassert_fail(const char *expr, const char *file, int line)
{
    kpanic("assertion failed: %s at %s:%d", expr, file, line);
}
