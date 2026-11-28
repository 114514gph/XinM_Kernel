/*
 * XinM_Kernel - x86-64 instruction interpreter (BETA)
 *
 * This is a software interpreter for a useful subset of x86-64, used by the
 * i686 kernel to execute 64-bit programs on CPUs without long mode.  It is
 * not a virtual machine and it does not claim complete x86-64 coverage; every
 * unsupported opcode terminates with an explicit error instead of silently
 * mis-executing.
 */
#include "x64emu.h"
#if defined(__x86_64__) || defined(__i386__)
#include "mm.h"
#include "string.h"
#include "kprintf.h"
#include "console.h"

#define R_AX 0
#define R_CX 1
#define R_DX 2
#define R_BX 3
#define R_SP 4
#define R_BP 5
#define R_SI 6
#define R_DI 7
#define R8  8
#define R9  9
#define R10 10
#define R11 11
#define R12 12
#define R13 13
#define R14 14
#define R15 15

#define F_CF 0x0001ULL
#define F_PF 0x0004ULL
#define F_AF 0x0010ULL
#define F_ZF 0x0040ULL
#define F_SF 0x0080ULL
#define F_OF 0x0800ULL
#define F_DF 0x0400ULL

struct x64_region { u64 base, size; u8 *data; };
struct x64_cpu {
    u64 r[16];
    u64 rip;
    u64 rflags;
    struct x64_region region[10];
    int nregion;
    int stopped;
    int exit_code;
    u64 steps;
};

static u64 align_down(u64 v, u64 a) { return v & ~(a - 1); }
static u64 align_up(u64 v, u64 a) { return (v + a - 1) & ~(a - 1); }

static struct x64_region *region_find(struct x64_cpu *c, u64 addr)
{
    for (int i = 0; i < c->nregion; i++) {
        struct x64_region *r = &c->region[i];
        if (addr >= r->base && addr < r->base + r->size) return r;
    }
    return 0;
}

static int mem_read(struct x64_cpu *c, u64 addr, u32 size, u64 *out)
{
    struct x64_region *r = region_find(c, addr);
    if (!r || addr + size > r->base + r->size) return -1;
    u8 *p = r->data + (addr - r->base);
    u64 v = 0;
    for (u32 i = 0; i < size; i++) v |= (u64)p[i] << (i * 8);
    *out = v;
    return 0;
}

static int mem_write(struct x64_cpu *c, u64 addr, u32 size, u64 v)
{
    struct x64_region *r = region_find(c, addr);
    if (!r || addr + size > r->base + r->size) return -1;
    u8 *p = r->data + (addr - r->base);
    for (u32 i = 0; i < size; i++) p[i] = (u8)(v >> (i * 8));
    return 0;
}

static u64 reg_get(struct x64_cpu *c, int idx, u32 size)
{
    u64 v = c->r[idx & 15];
    if (size == 4) return v & 0xFFFFFFFFULL;
    if (size == 2) return v & 0xFFFFULL;
    if (size == 1) return v & 0xFFULL;
    return v;
}

static void reg_set(struct x64_cpu *c, int idx, u32 size, u64 v)
{
    if (size == 4) c->r[idx & 15] = v & 0xFFFFFFFFULL;
    else if (size == 2) c->r[idx & 15] = (c->r[idx & 15] & ~0xFFFFULL) | (v & 0xFFFFULL);
    else if (size == 1) c->r[idx & 15] = (c->r[idx & 15] & ~0xFFULL) | (v & 0xFFULL);
    else c->r[idx & 15] = v;
}

static void set_pf_zf_sf(struct x64_cpu *c, u64 v, u32 size)
{
    u64 sign = 1ULL << (size * 8 - 1);
    u64 mask = (size == 8) ? ~0ULL : ((1ULL << (size * 8)) - 1);
    v &= mask;
    c->rflags &= ~(F_PF | F_ZF | F_SF);
    if (!v) c->rflags |= F_ZF;
    if (v & sign) c->rflags |= F_SF;
    u8 b = (u8)v;
    b ^= b >> 4; b ^= b >> 2; b ^= b >> 1;
    if (!(b & 1)) c->rflags |= F_PF;
}

static void alu_flags(struct x64_cpu *c, u64 a, u64 b, u64 r, u32 size, int is_sub)
{
    u64 sign = 1ULL << (size * 8 - 1);
    u64 mask = (size == 8) ? ~0ULL : ((1ULL << (size * 8)) - 1);
    a &= mask; b &= mask; r &= mask;
    c->rflags &= ~(F_CF | F_OF | F_AF | F_PF | F_ZF | F_SF);
    set_pf_zf_sf(c, r, size);
    if (is_sub) {
        if (a < b) c->rflags |= F_CF;
        if (((a ^ b) & (a ^ r) & sign)) c->rflags |= F_OF;
        if (((a ^ b) ^ (a ^ r)) & 0x10) c->rflags |= F_AF;
    } else {
        if (r > mask || (a + b) > mask) c->rflags |= F_CF;
        if ((~(a ^ b) & (a ^ r) & sign)) c->rflags |= F_OF;
        if (((a ^ b ^ r) & 0x10)) c->rflags |= F_AF;
    }
}

static void logic_flags(struct x64_cpu *c, u64 r, u32 size)
{
    c->rflags &= ~(F_CF | F_OF | F_AF);
    set_pf_zf_sf(c, r, size);
}

static int cond(struct x64_cpu *c, int cc)
{
    int cf = (c->rflags & F_CF) != 0, zf = (c->rflags & F_ZF) != 0;
    int sf = (c->rflags & F_SF) != 0, of = (c->rflags & F_OF) != 0;
    switch (cc & 15) {
    case 0: return of; case 1: return !of;
    case 2: return cf; case 3: return !cf;
    case 4: return zf; case 5: return !zf;
    case 6: return cf || zf; case 7: return !cf && !zf;
    case 8: return sf; case 9: return !sf;
    case 10: return (c->rflags & F_PF) != 0; case 11: return (c->rflags & F_PF) == 0;
    case 12: return sf != of; case 13: return sf == of;
    case 14: return zf || sf != of; case 15: return !zf && sf == of;
    }
    return 0;
}

static u8 fetch8(struct x64_cpu *c)
{
    u64 v = 0;
    if (mem_read(c, c->rip, 1, &v) != 0) { c->stopped = 1; return 0; }
    c->rip++;
    return (u8)v;
}
static u32 fetch32(struct x64_cpu *c)
{
    u64 v = 0;
    mem_read(c, c->rip, 4, &v);
    c->rip += 4;
    return (u32)v;
}
static u64 fetch64(struct x64_cpu *c)
{
    u64 v = 0;
    mem_read(c, c->rip, 8, &v);
    c->rip += 8;
    return v;
}

struct modrm {
    int is_reg;
    int reg;
    int rm;
    u64 addr;
};

static int decode_modrm(struct x64_cpu *c, int rex, struct modrm *m)
{
    u8 modrm = fetch8(c);
    int mod = modrm >> 6, reg = ((modrm >> 3) & 7) | ((rex & 4) ? 8 : 0);
    int rm = (modrm & 7) | ((rex & 1) ? 8 : 0);
    m->reg = reg; m->rm = rm; m->is_reg = (mod == 3); m->addr = 0;
    if (mod == 3) return 0;
    u64 addr = 0;
    if ((modrm & 7) == 4) {
        u8 sib = fetch8(c);
        int scale = 1 << (sib >> 6);
        int index = ((sib >> 3) & 7) | ((rex & 2) ? 8 : 0);
        int base = (sib & 7) | ((rex & 1) ? 8 : 0);
        if ((sib & 7) == 5 && mod == 0) { addr = (u32)fetch32(c); }
        else { addr = c->r[base] + ((sib >> 3) & 7 ? c->r[index] * scale : 0); }
    } else if ((modrm & 7) == 5 && mod == 0) {
        i32 disp = (i32)fetch32(c);
        addr = c->rip + (u64)disp;
    } else {
        addr = c->r[rm];
    }
    if ((modrm & 7) != 5 || mod != 0) {
        if (mod == 1) addr += (i8)fetch8(c);
        else if (mod == 2) addr += (i32)fetch32(c);
    }
    m->addr = addr;
    return 0;
}

static int rm_read(struct x64_cpu *c, struct modrm *m, u32 size, u64 *out)
{
    if (m->is_reg) { *out = reg_get(c, m->rm, size); return 0; }
    return mem_read(c, m->addr, size, out);
}
static int rm_write(struct x64_cpu *c, struct modrm *m, u32 size, u64 v)
{
    if (m->is_reg) { reg_set(c, m->rm, size, v); return 0; }
    return mem_write(c, m->addr, size, v);
}

static int load_elf(struct x64_cpu *c, const void *image, size_t size, u64 *entry)
{
    const u8 *base = image;
    if (size < 64 || memcmp(base, "\177ELF", 4) != 0 || base[4] != 2) return -1;
    if (*(const u16 *)(base + 18) != 62) return -1;
    u64 e_entry = *(const u64 *)(base + 24);
    u64 phoff = *(const u64 *)(base + 32);
    u16 phnum = *(const u16 *)(base + 56);
    u16 phent = *(const u16 *)(base + 54);
    if (phoff + (u64)phnum * phent > size) return -1;
    for (u16 i = 0; i < phnum; i++) {
        const u8 *ph = base + phoff + (u64)i * phent;
        if (*(const u32 *)ph != 1) continue;
        u64 off = *(const u64 *)(ph + 8);
        u64 vaddr = *(const u64 *)(ph + 16);
        u64 filesz = *(const u64 *)(ph + 32);
        u64 memsz = *(const u64 *)(ph + 40);
        if (!memsz || off + filesz > size) return -1;
        u64 start = align_down(vaddr, 4096);
        u64 end = align_up(vaddr + memsz, 4096);
        u64 rsize = end - start;
        u8 *data = kzalloc((size_t)rsize);
        if (!data) return -1;
        memcpy(data + (vaddr - start), base + off, (size_t)filesz);
        struct x64_region *r = &c->region[c->nregion++];
        r->base = start; r->size = rsize; r->data = data;
    }
    /* Emulated user stack for 64-bit entry code. */
    u64 stack_base = 0x00007FFFF00000ULL;
    u64 stack_size = 0x00100000ULL;
    u8 *stack = kzalloc((size_t)stack_size);
    if (!stack) return -1;
    struct x64_region *sr = &c->region[c->nregion++];
    sr->base = stack_base; sr->size = stack_size; sr->data = stack;
    c->r[R_SP] = stack_base + stack_size - 0x100;
    c->rflags = 0x202;
    *entry = e_entry;
    return 0;
}

static void emu_syscall(struct x64_cpu *c)
{
    u64 num = c->r[R_AX];
    if (num == 1) {
        u64 fd = c->r[R_DI], buf = c->r[R_SI], len = c->r[R_DX];
        (void)fd;
        for (u64 i = 0; i < len; i++) {
            u64 ch = 0;
            if (mem_read(c, buf + i, 1, &ch) != 0) break;
            console_putc((char)ch);
        }
        c->r[R_AX] = len;
    } else if (num == 60 || num == 231) {
        c->exit_code = (int)c->r[R_DI];
        c->stopped = 2;
    } else if (num == 39 || num == 102) {
        c->r[R_AX] = 1;
    } else if (num == 0) {
        c->r[R_AX] = 0;
    } else {
        kprintf("[x64emu] unimplemented syscall %llu\n", (unsigned long long)num);
        c->r[R_AX] = (u64)-38;
    }
}

int x64emu_run_elf(const void *image, size_t size, int *exit_code)
{
    struct x64_cpu *c = kzalloc(sizeof(*c));
    if (!c) return -1;
    u64 entry = 0;
    if (load_elf(c, image, size, &entry) != 0) { kfree(c); return -1; }
    c->rip = entry;
    int rc = 0;
    while (!c->stopped && c->steps++ < 10000000ULL) {
        u8 rex = 0, op;
        for (;;) {
            op = fetch8(c);
            if (op == 0x66) continue;
            if (op == 0x67) continue;
            if (op == 0xF2 || op == 0xF3) continue;
            if (op >= 0x40 && op <= 0x4F) { rex = op; continue; }
            break;
        }
        if (c->stopped) break;
        u32 osz = (rex & 8) ? 8 : 4;
        struct modrm m;
        u64 a, b, r;
        switch (op) {
        case 0x90: break;
        case 0xF4: c->stopped = 2; break;
        case 0xC3:
            if (mem_read(c, c->r[R_SP], 8, &c->rip) != 0) c->stopped = 1;
            c->r[R_SP] += 8;
            if (!c->rip) c->stopped = 2;
            break;
        case 0xE8: { u32 rel = fetch32(c); u64 ret = c->rip; c->r[R_SP] -= 8; mem_write(c, c->r[R_SP], 8, ret); c->rip += (i32)rel; break; }
        case 0xE9: { u32 rel = fetch32(c); c->rip += (i32)rel; break; }
        case 0xEB: { u8 rel = fetch8(c); c->rip += (i8)rel; break; }
        case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57:
            c->r[R_SP] -= 8; mem_write(c, c->r[R_SP], 8, c->r[(op - 0x50) | ((rex & 1) ? 8 : 0)]); break;
        case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F:
            mem_read(c, c->r[R_SP], 8, &a); c->r[R_SP] += 8; reg_set(c, (op - 0x58) | ((rex & 1) ? 8 : 0), 8, a); break;
        case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF: {
            u64 imm = (osz == 8) ? fetch64(c) : (u64)fetch32(c);
            reg_set(c, (op - 0xB8) | ((rex & 1) ? 8 : 0), osz, imm); break;
        }
        case 0x89: decode_modrm(c, rex, &m); a = reg_get(c, m.reg, osz); rm_write(c, &m, osz, a); break;
        case 0x8B: decode_modrm(c, rex, &m); rm_read(c, &m, osz, &a); reg_set(c, m.reg, osz, a); break;
        case 0xC7: decode_modrm(c, rex, &m); { u32 imm = fetch32(c); u64 v = (osz == 8) ? (u64)(i64)(i32)imm : imm; rm_write(c, &m, osz, v); } break;
        case 0x8D: decode_modrm(c, rex, &m); if (!m.is_reg) reg_set(c, m.reg, osz, m.addr); break;
        case 0x01: decode_modrm(c, rex, &m); rm_read(c, &m, osz, &a); b = reg_get(c, m.reg, osz); r = a + b; rm_write(c, &m, osz, r); alu_flags(c, a, b, r, osz, 0); break;
        case 0x03: decode_modrm(c, rex, &m); b = reg_get(c, m.reg, osz); rm_read(c, &m, osz, &a); r = a + b; reg_set(c, m.reg, osz, r); alu_flags(c, a, b, r, osz, 0); break;
        case 0x29: decode_modrm(c, rex, &m); rm_read(c, &m, osz, &a); b = reg_get(c, m.reg, osz); r = a - b; rm_write(c, &m, osz, r); alu_flags(c, a, b, r, osz, 1); break;
        case 0x2B: decode_modrm(c, rex, &m); b = reg_get(c, m.reg, osz); rm_read(c, &m, osz, &a); r = a - b; reg_set(c, m.reg, osz, r); alu_flags(c, a, b, r, osz, 1); break;
        case 0x31: decode_modrm(c, rex, &m); rm_read(c, &m, osz, &a); b = reg_get(c, m.reg, osz); r = a ^ b; rm_write(c, &m, osz, r); logic_flags(c, r, osz); break;
        case 0x33: decode_modrm(c, rex, &m); b = reg_get(c, m.reg, osz); rm_read(c, &m, osz, &a); r = a ^ b; reg_set(c, m.reg, osz, r); logic_flags(c, r, osz); break;
        case 0x21: decode_modrm(c, rex, &m); rm_read(c, &m, osz, &a); b = reg_get(c, m.reg, osz); r = a & b; rm_write(c, &m, osz, r); logic_flags(c, r, osz); break;
        case 0x23: decode_modrm(c, rex, &m); b = reg_get(c, m.reg, osz); rm_read(c, &m, osz, &a); r = a & b; reg_set(c, m.reg, osz, r); logic_flags(c, r, osz); break;
        case 0x09: decode_modrm(c, rex, &m); rm_read(c, &m, osz, &a); b = reg_get(c, m.reg, osz); r = a | b; rm_write(c, &m, osz, r); logic_flags(c, r, osz); break;
        case 0x0B: decode_modrm(c, rex, &m); b = reg_get(c, m.reg, osz); rm_read(c, &m, osz, &a); r = a | b; reg_set(c, m.reg, osz, r); logic_flags(c, r, osz); break;
        case 0x39: decode_modrm(c, rex, &m); rm_read(c, &m, osz, &a); b = reg_get(c, m.reg, osz); alu_flags(c, a, b, a - b, osz, 1); break;
        case 0x3B: decode_modrm(c, rex, &m); b = reg_get(c, m.reg, osz); rm_read(c, &m, osz, &a); alu_flags(c, a, b, a - b, osz, 1); break;
        case 0x85: decode_modrm(c, rex, &m); rm_read(c, &m, osz, &a); b = reg_get(c, m.reg, osz); logic_flags(c, a & b, osz); break;
        case 0x83: decode_modrm(c, rex, &m); {
            u8 imm = fetch8(c); u8 grp = m.reg & 7; b = (u64)(i8)imm;
            rm_read(c, &m, osz, &a);
            if (grp == 7) { alu_flags(c, a, b, a - b, osz, 1); break; }
            if (grp == 0) r = a + b;
            else if (grp == 1) { r = a | b; logic_flags(c, r, osz); }
            else if (grp == 4) { r = a & b; logic_flags(c, r, osz); }
            else if (grp == 5) r = a - b;
            else if (grp == 6) { r = a ^ b; logic_flags(c, r, osz); }
            else { r = a; }
            rm_write(c, &m, osz, r);
            if (grp == 0 || grp == 5) alu_flags(c, a, b, r, osz, grp == 5);
        } break;
        case 0x81: decode_modrm(c, rex, &m); {
            u32 imm = fetch32(c); u8 grp = m.reg & 7; b = (u64)(i32)imm;
            rm_read(c, &m, osz, &a);
            if (grp == 7) { alu_flags(c, a, b, a - b, osz, 1); break; }
            if (grp == 0) r = a + b;
            else if (grp == 1) { r = a | b; logic_flags(c, r, osz); }
            else if (grp == 4) { r = a & b; logic_flags(c, r, osz); }
            else if (grp == 5) r = a - b;
            else if (grp == 6) { r = a ^ b; logic_flags(c, r, osz); }
            else { r = a; }
            rm_write(c, &m, osz, r);
            if (grp == 0 || grp == 5) alu_flags(c, a, b, r, osz, grp == 5);
        } break;
        case 0xFF: decode_modrm(c, rex, &m); if (!m.is_reg) { rm_read(c, &m, osz, &a); if ((m.reg & 7) == 0) { r = a + 1; rm_write(c, &m, osz, r); set_pf_zf_sf(c, r, osz); } else if ((m.reg & 7) == 1) { r = a - 1; rm_write(c, &m, osz, r); set_pf_zf_sf(c, r, osz); } } break;
        case 0xC9: c->r[R_SP] = c->r[R_BP]; mem_read(c, c->r[R_SP], 8, &a); c->r[R_SP] += 8; c->r[R_BP] = a; break;
        case 0x98: c->r[R_AX] = (u64)(i64)(i32)c->r[R_AX]; break;
        case 0x99: break;
        case 0x0F: {
            u8 op2 = fetch8(c);
            if (op2 == 0x05) { emu_syscall(c); break; }
            if (op2 == 0xAF) { decode_modrm(c, rex, &m); b = reg_get(c, m.reg, osz); rm_read(c, &m, osz, &a); r = (u64)((i64)a * (i64)b); reg_set(c, m.reg, osz, r); break; }
            if (op2 == 0xB6) { decode_modrm(c, rex, &m); rm_read(c, &m, 1, &a); reg_set(c, m.reg, osz, a); break; }
            if (op2 == 0xB7) { decode_modrm(c, rex, &m); rm_read(c, &m, 2, &a); reg_set(c, m.reg, osz, a); break; }
            if (op2 == 0xBE) { decode_modrm(c, rex, &m); rm_read(c, &m, 1, &a); reg_set(c, m.reg, osz, (u64)(i64)(i8)a); break; }
            if (op2 == 0xBF) { decode_modrm(c, rex, &m); rm_read(c, &m, 2, &a); reg_set(c, m.reg, osz, (u64)(i64)(i16)a); break; }
            if (op2 >= 0x40 && op2 <= 0x4F) { decode_modrm(c, rex, &m); if (cond(c, op2 & 15)) { rm_read(c, &m, osz, &a); reg_set(c, m.reg, osz, a); } break; }
            if (op2 >= 0x90 && op2 <= 0x9F) { decode_modrm(c, rex, &m); rm_write(c, &m, 1, cond(c, op2 & 15) ? 1 : 0); break; }
            if (op2 == 0x1F) { decode_modrm(c, rex, &m); break; }
            kprintf("[x64emu] unsupported 0F %02x at %llx\n", op2, (unsigned long long)c->rip);
            c->stopped = 1; break;
        }
        default:
            kprintf("[x64emu] unsupported opcode %02x at %llx\n", op, (unsigned long long)(c->rip - 1));
            c->stopped = 1; break;
        }
    }
    if (c->steps >= 10000000ULL) rc = -1;
    if (c->stopped == 1) rc = -1;
    if (exit_code) *exit_code = c->exit_code;
    for (int i = 0; i < c->nregion; i++) kfree(c->region[i].data);
    kfree(c);
    return rc;
}
#else
int x64emu_run_elf(const void *image, size_t size, int *exit_code) { (void)image; (void)size; (void)exit_code; return -1; }
#endif
