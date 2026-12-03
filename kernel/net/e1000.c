/*
 * XinM_Kernel - Intel 82540EM (e1000) PCI NIC driver
 *
 * Polling driver with 32 RX / 32 TX descriptors.  No interrupts are used;
 * net_poll() drains the RX ring from the kernel network task.
 */
#include "net.h"
#include "pci.h"
#include "io.h"
#include "mm.h"
#include "kprintf.h"
#include "string.h"
#include "sched.h"
#include "timer.h"

#define E1000_VENDOR 0x8086
#define E1000_DEVICE 0x100E

#define E1000_CTRL   0x0000
#define E1000_STATUS 0x0008
#define E1000_EERD   0x0014
#define E1000_ICR    0x00C0
#define E1000_IMC    0x00D4
#define E1000_RCTL   0x0100
#define E1000_TCTL   0x0400
#define E1000_RDBAL  0x2800
#define E1000_RDBAH  0x2804
#define E1000_RDLEN  0x2808
#define E1000_RDH    0x2810
#define E1000_RDT    0x2818
#define E1000_TDBAL  0x3800
#define E1000_TDBAH  0x3804
#define E1000_TDLEN  0x3808
#define E1000_TDH    0x3810
#define E1000_TDT    0x3818
#define E1000_RAL    0x5400
#define E1000_RAH    0x5404

#define CTRL_RST  (1u << 26)
#define CTRL_SLU  (1u << 6)
#define STATUS_LU (1u << 1)

#define RCTL_EN   (1u << 1)
#define RCTL_SBP  (1u << 2)
#define RCTL_BAM  (1u << 15)
#define RCTL_SECRC (1u << 26)

#define TCTL_EN   (1u << 1)
#define TCTL_PSP  (1u << 3)
#define TCTL_CT   (0x10u << 4)
#define TCTL_COLD (0x40u << 12)

#define RX_DESC_N 32
#define TX_DESC_N 32
#define RX_BUF_SZ 2048
#define TX_BUF_SZ 2048

struct e1000_rx_desc {
    u64 addr;
    u16 length;
    u16 checksum;
    u8  status;
    u8  errors;
    u16 special;
} PACKED;

struct e1000_tx_desc {
    u64 addr;
    u16 length;
    u8  cso;
    u8  cmd;
    u8  status;
    u8  css;
    u16 special;
} PACKED;

struct e1000_dev {
    u8 *mmio;
    u32 mmio_phys;
    u8  mac[NET_ETH_ALEN];
    struct e1000_rx_desc *rx_desc;
    struct e1000_tx_desc *tx_desc;
    u64 rx_desc_phys;
    u64 tx_desc_phys;
    u64 rx_buf_phys;
    u64 tx_buf_phys;
    u32 rx_cur;
    u32 tx_cur;
    int present;
};

static struct e1000_dev g_e1000;

static u32 e1000_read(u32 reg)
{
    return *(volatile u32 *)(g_e1000.mmio + reg);
}

static void e1000_write(u32 reg, u32 value)
{
    *(volatile u32 *)(g_e1000.mmio + reg) = value;
    __asm__ volatile ("mfence" ::: "memory");
}

static void e1000_delay_ms(u32 ms)
{
    if (current)
        task_sleep_ms(ms);
    else
        timer_delay_ms(ms);
}

static u16 e1000_eeprom_read(u8 addr)
{
    e1000_write(E1000_EERD, ((u32)addr << 8) | 1u);
    for (u32 i = 0; i < 1000; i++) {
        u32 v = e1000_read(E1000_EERD);
        if (v & (1u << 4))
            return (u16)(v >> 16);
        e1000_delay_ms(1);
    }
    return 0xFFFF;
}

static void e1000_read_mac(void)
{
    u32 ral = e1000_read(E1000_RAL);
    u32 rah = e1000_read(E1000_RAH);

    if (ral == 0 || ral == 0xFFFFFFFFu || (ral == 0 && rah == 0)) {
        u16 w0 = e1000_eeprom_read(0);
        u16 w1 = e1000_eeprom_read(1);
        u16 w2 = e1000_eeprom_read(2);
        if (w0 != 0xFFFF && (w0 | w1 | w2)) {
            g_e1000.mac[0] = (u8)(w0 & 0xFF);
            g_e1000.mac[1] = (u8)((w0 >> 8) & 0xFF);
            g_e1000.mac[2] = (u8)(w1 & 0xFF);
            g_e1000.mac[3] = (u8)((w1 >> 8) & 0xFF);
            g_e1000.mac[4] = (u8)(w2 & 0xFF);
            g_e1000.mac[5] = (u8)((w2 >> 8) & 0xFF);
            return;
        }
    }

    g_e1000.mac[0] = (u8)(ral & 0xFF);
    g_e1000.mac[1] = (u8)((ral >> 8) & 0xFF);
    g_e1000.mac[2] = (u8)((ral >> 16) & 0xFF);
    g_e1000.mac[3] = (u8)((ral >> 24) & 0xFF);
    g_e1000.mac[4] = (u8)(rah & 0xFF);
    g_e1000.mac[5] = (u8)((rah >> 8) & 0xFF);

    if ((g_e1000.mac[0] | g_e1000.mac[1] | g_e1000.mac[2] |
         g_e1000.mac[3] | g_e1000.mac[4] | g_e1000.mac[5]) == 0) {
        g_e1000.mac[0] = 0x52; g_e1000.mac[1] = 0x54; g_e1000.mac[2] = 0x00;
        g_e1000.mac[3] = 0x12; g_e1000.mac[4] = 0x34; g_e1000.mac[5] = 0x56;
    }
}

static int e1000_setup_rings(void)
{
    u32 rx_pages = (RX_DESC_N * RX_BUF_SZ + PAGE_SIZE_ - 1) / PAGE_SIZE_;
    u32 tx_pages = (TX_DESC_N * TX_BUF_SZ + PAGE_SIZE_ - 1) / PAGE_SIZE_;

    g_e1000.rx_desc_phys = pmm_alloc_pages_zeroed(1);
    g_e1000.tx_desc_phys = pmm_alloc_pages_zeroed(1);
    if (!g_e1000.rx_desc_phys || !g_e1000.tx_desc_phys)
        return -1;

    g_e1000.rx_desc = (struct e1000_rx_desc *)phys_to_virt(g_e1000.rx_desc_phys);
    g_e1000.tx_desc = (struct e1000_tx_desc *)phys_to_virt(g_e1000.tx_desc_phys);

    g_e1000.rx_buf_phys = pmm_alloc_pages_zeroed(rx_pages);
    g_e1000.tx_buf_phys = pmm_alloc_pages_zeroed(tx_pages);
    if (!g_e1000.rx_buf_phys || !g_e1000.tx_buf_phys)
        return -1;

    for (u32 i = 0; i < RX_DESC_N; i++) {
        g_e1000.rx_desc[i].addr = g_e1000.rx_buf_phys + (u64)i * RX_BUF_SZ;
        g_e1000.rx_desc[i].status = 0;
    }
    for (u32 i = 0; i < TX_DESC_N; i++) {
        g_e1000.tx_desc[i].addr = g_e1000.tx_buf_phys + (u64)i * TX_BUF_SZ;
        g_e1000.tx_desc[i].status = 1; /* free */
    }

    e1000_write(E1000_RDBAL, (u32)(g_e1000.rx_desc_phys & 0xFFFFFFFFu));
    e1000_write(E1000_RDBAH, (u32)(g_e1000.rx_desc_phys >> 32));
    e1000_write(E1000_RDLEN, RX_DESC_N * sizeof(struct e1000_rx_desc));
    e1000_write(E1000_RDH, 0);
    e1000_write(E1000_RDT, RX_DESC_N - 1);

    e1000_write(E1000_TDBAL, (u32)(g_e1000.tx_desc_phys & 0xFFFFFFFFu));
    e1000_write(E1000_TDBAH, (u32)(g_e1000.tx_desc_phys >> 32));
    e1000_write(E1000_TDLEN, TX_DESC_N * sizeof(struct e1000_tx_desc));
    e1000_write(E1000_TDH, 0);
    e1000_write(E1000_TDT, 0);

    g_e1000.rx_cur = 0;
    g_e1000.tx_cur = 0;
    return 0;
}

int e1000_init(void)
{
    struct pci_device *d = pci_find(E1000_VENDOR, E1000_DEVICE);
    if (!d) {
        /* QEMU q35 may expose 82540EM as 0x100E; also accept 0x100F. */
        d = pci_find(E1000_VENDOR, 0x100F);
    }
    if (!d) {
        kprintf("[net] e1000 not found on PCI bus\n");
        return -1;
    }

    u32 bar = d->bar[0] & ~0xFu;
    if (!bar || d->bar_is_io[0]) {
        kprintf("[net] e1000 BAR0 is not MMIO\n");
        return -1;
    }

    u32 cmd = pci_read32(d->bus, d->slot, d->func, 0x04);
    pci_write32(d->bus, d->slot, d->func, 0x04, cmd | 0x6); /* MEM | BUS MASTER */

    memset(&g_e1000, 0, sizeof(g_e1000));
    g_e1000.mmio_phys = bar;
    g_e1000.mmio = (u8 *)phys_to_virt(bar);

    e1000_write(E1000_IMC, 0xFFFFFFFFu);
    e1000_write(E1000_CTRL, e1000_read(E1000_CTRL) | CTRL_RST);
    for (u32 i = 0; i < 100; i++) {
        if (!(e1000_read(E1000_CTRL) & CTRL_RST))
            break;
        e1000_delay_ms(1);
    }
    e1000_write(E1000_CTRL, e1000_read(E1000_CTRL) | CTRL_SLU);
    e1000_read(E1000_ICR);

    e1000_read_mac();

    if (e1000_setup_rings() != 0) {
        kprintf("[net] e1000 ring allocation failed\n");
        return -1;
    }

    e1000_write(E1000_RCTL, RCTL_EN | RCTL_SBP | RCTL_BAM | RCTL_SECRC);
    e1000_write(E1000_TCTL, TCTL_EN | TCTL_PSP | TCTL_CT | TCTL_COLD);

    g_e1000.present = 1;
    kprintf("[net] e1000 at PCI %02x:%02x.%u BAR=%08x MAC=%02x:%02x:%02x:%02x:%02x:%02x\n",
            d->bus, d->slot, d->func, bar,
            g_e1000.mac[0], g_e1000.mac[1], g_e1000.mac[2],
            g_e1000.mac[3], g_e1000.mac[4], g_e1000.mac[5]);

    for (u32 i = 0; i < 200; i++) {
        if (e1000_read(E1000_STATUS) & STATUS_LU)
            break;
        e1000_delay_ms(10);
    }
    kprintf("[net] e1000 link %s\n", (e1000_read(E1000_STATUS) & STATUS_LU) ? "up" : "down");
    return 0;
}

int e1000_link_up(void)
{
    return g_e1000.present && (e1000_read(E1000_STATUS) & STATUS_LU);
}

const u8 *e1000_mac(void)
{
    return g_e1000.mac;
}

int e1000_send(const void *frame, u16 len)
{
    if (!g_e1000.present || len == 0 || len > TX_BUF_SZ)
        return -1;

    u32 idx = g_e1000.tx_cur;
    struct e1000_tx_desc *td = &g_e1000.tx_desc[idx];

    for (u32 spin = 0; spin < 2000000u; spin++) {
        if (td->status & 1)
            break;
        __asm__ volatile ("pause");
    }
    if (!(td->status & 1)) {
        kprintf("[net] e1000 TX ring full\n");
        return -1;
    }

    u8 *buf = (u8 *)phys_to_virt(g_e1000.tx_buf_phys + (u64)idx * TX_BUF_SZ);
    memcpy(buf, frame, len);
    td->addr = g_e1000.tx_buf_phys + (u64)idx * TX_BUF_SZ;
    td->length = len;
    td->cso = 0;
    td->cmd = 0x01 | 0x02 | 0x08; /* EOP | IFCS | RS */
    td->status = 0;
    td->css = 0;
    td->special = 0;
    __asm__ volatile ("mfence" ::: "memory");

    g_e1000.tx_cur = (idx + 1) % TX_DESC_N;
    e1000_write(E1000_TDT, g_e1000.tx_cur);

    for (u32 spin = 0; spin < 2000000u; spin++) {
        if (td->status & 1)
            return 0;
        __asm__ volatile ("pause");
    }
    kprintf("[net] e1000 TX timeout\n");
    return -1;
}

int e1000_poll(u8 *buf, u16 cap, u16 *out_len)
{
    if (!g_e1000.present)
        return 0;

    u32 idx = g_e1000.rx_cur;
    struct e1000_rx_desc *rd = &g_e1000.rx_desc[idx];
    if (!(rd->status & 1))
        return 0;

    u16 len = rd->length;
    if (len > RX_BUF_SZ) len = RX_BUF_SZ;
    if (len > cap) len = cap;
    memcpy(buf, phys_to_virt(rd->addr), len);
    if (out_len) *out_len = len;

    rd->status = 0;
    g_e1000.rx_cur = (idx + 1) % RX_DESC_N;
    /* RDT is the last descriptor handed back to hardware, not the next one. */
    e1000_write(E1000_RDT, idx);
    return 1;
}
