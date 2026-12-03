/*
 * XinM_Kernel - IPv4 / ARP / ICMP / UDP / DHCP / DNS / minimal TCP
 *
 * Single-interface stack for the e1000 driver.  The network service task
 * owns all ring access; callbacks run in that task's context.
 */
#include "net.h"
#include "mm.h"
#include "string.h"
#include "kprintf.h"
#include "sched.h"
#include "timer.h"

#define NET_FRAME_MAX 1600
#define ARP_CACHE_N 8
#define DHCP_MAGIC 0x63825363u

struct eth_hdr {
    u8 dst[6];
    u8 src[6];
    u16 type;
} PACKED;

struct arp_pkt {
    u16 htype;
    u16 ptype;
    u8 hlen;
    u8 plen;
    u16 op;
    u8 sha[6];
    u32 spa;
    u8 tha[6];
    u32 tpa;
} PACKED;

struct ip_hdr {
    u8 ver_ihl;
    u8 tos;
    u16 total_len;
    u16 id;
    u16 frag;
    u8 ttl;
    u8 proto;
    u16 checksum;
    u32 src;
    u32 dst;
} PACKED;

struct icmp_hdr {
    u8 type;
    u8 code;
    u16 checksum;
    u16 id;
    u16 seq;
} PACKED;

struct udp_hdr {
    u16 sport;
    u16 dport;
    u16 len;
    u16 checksum;
} PACKED;

struct tcp_hdr {
    u16 sport;
    u16 dport;
    u32 seq;
    u32 ack;
    u8 data_off;
    u8 flags;
    u16 window;
    u16 checksum;
    u16 urg;
} PACKED;

struct dhcp_pkt {
    u8 op;
    u8 htype;
    u8 hlen;
    u8 hops;
    u32 xid;
    u16 secs;
    u16 flags;
    u32 ciaddr;
    u32 yiaddr;
    u32 siaddr;
    u32 giaddr;
    u8 chaddr[16];
    u8 sname[64];
    u8 file[128];
    u32 magic;
    u8 opts[160];
} PACKED;

#define TCP_FIN 0x01
#define TCP_SYN 0x02
#define TCP_RST 0x04
#define TCP_PSH 0x08
#define TCP_ACK 0x10

static struct net_config g_cfg;
static struct net_stats g_stats;
static u32 g_ip_id = 1;
static u8 g_bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
static int g_ready;

struct arp_entry {
    u32 ip;
    u8 mac[6];
    u64 updated;
    u8 valid;
};
static struct arp_entry g_arp[ARP_CACHE_N];

/* DHCP state */
static u32 g_dhcp_xid = 0x58494E4Du;
static u32 g_dhcp_offer;
static u32 g_dhcp_server;
static u32 g_dhcp_mask;
static u32 g_dhcp_gw;
static u32 g_dhcp_dns;
static u8  g_dhcp_type;

/* DNS state */
static u16 g_dns_id = 0x584D;
static u32 g_dns_answer;
static u8  g_dns_ok;

/* ICMP ping state */
static u16 g_ping_id = 0x584D;
static u16 g_ping_seq;
static u8  g_ping_reply;
static u64 g_ping_rtt;

/* Minimal TCP client state */
struct tcp_client {
    u32 sip;
    u32 dip;
    u16 sport;
    u16 dport;
    u32 snd_nxt;
    u32 snd_una;
    u32 rcv_nxt;
    u8  state;
    u8  connected;
    u8  got_fin;
    u8  reset;
    u8  rx[4096];
    u32 rxlen;
};
static struct tcp_client g_tcp;

static inline u16 htons16(u16 v) { return (u16)((v << 8) | (v >> 8)); }
static inline u16 ntohs16(u16 v) { return htons16(v); }
static inline u32 htonl32(u32 v)
{
    return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
           ((v & 0x00FF0000u) >> 8)  | ((v & 0xFF000000u) >> 24);
}
static inline u32 ntohl32(u32 v) { return htonl32(v); }

static u16 checksum_finish(u32 sum)
{
    while (sum >> 16)
        sum = (sum & 0xFFFFu) + (sum >> 16);
    return (u16)(~sum & 0xFFFFu);
}

u16 net_checksum(const void *data, u16 len)
{
    const u8 *p = (const u8 *)data;
    u32 sum = 0;
    while (len > 1) {
        sum += ((u32)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len)
        sum += (u32)p[0] << 8;
    return checksum_finish(sum);
}

static u16 tcp_checksum(u32 src, u32 dst, const u8 *tcp, u16 len)
{
    u32 sum = 0;
    sum += (src >> 16) + (src & 0xFFFFu);
    sum += (dst >> 16) + (dst & 0xFFFFu);
    sum += NET_IP_PROTO_TCP;
    sum += len;
    u16 n = len;
    const u8 *p = tcp;
    while (n > 1) {
        sum += ((u32)p[0] << 8) | p[1];
        p += 2;
        n -= 2;
    }
    if (n)
        sum += (u32)p[0] << 8;
    return checksum_finish(sum);
}

static const char *ip_str(u32 ip, char *buf)
{
    static char ring[4][16];
    static int slot;
    if (!buf) {
        buf = ring[slot];
        slot = (slot + 1) & 3;
    }
    ksnprintf(buf, 16, "%u.%u.%u.%u", (ip >> 24) & 0xFF,
              (ip >> 16) & 0xFF, (ip >> 8) & 0xFF, ip & 0xFF);
    return buf;
}

static int mac_equal(const u8 *a, const u8 *b)
{
    for (int i = 0; i < 6; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

static int net_eth_send(const u8 *dst, u16 type, const void *payload, u16 len)
{
    if (len > 1500) return -1;
    u8 frame[NET_FRAME_MAX];
    struct eth_hdr *eh = (struct eth_hdr *)frame;
    memcpy(eh->dst, dst, 6);
    memcpy(eh->src, g_cfg.mac, 6);
    eh->type = htons16(type);
    memcpy(frame + 14, payload, len);
    int r = e1000_send(frame, (u16)(14 + len));
    if (r == 0) {
        g_stats.tx_packets++;
        g_stats.tx_bytes += len + 14;
    }
    return r;
}

static void arp_cache_add(u32 ip, const u8 *mac)
{
    int free_idx = -1;
    for (int i = 0; i < ARP_CACHE_N; i++) {
        if (g_arp[i].valid && g_arp[i].ip == ip) {
            memcpy(g_arp[i].mac, mac, 6);
            g_arp[i].updated = timer_ms();
            return;
        }
        if (!g_arp[i].valid && free_idx < 0) free_idx = i;
    }
    if (free_idx < 0) free_idx = 0;
    g_arp[free_idx].ip = ip;
    memcpy(g_arp[free_idx].mac, mac, 6);
    g_arp[free_idx].updated = timer_ms();
    g_arp[free_idx].valid = 1;
}

static int arp_lookup(u32 ip, u8 *mac)
{
    for (int i = 0; i < ARP_CACHE_N; i++) {
        if (g_arp[i].valid && g_arp[i].ip == ip) {
            memcpy(mac, g_arp[i].mac, 6);
            return 0;
        }
    }
    return -1;
}

static void arp_send(u16 op, u32 target_ip, const u8 *target_mac)
{
    struct arp_pkt a;
    a.htype = htons16(1);
    a.ptype = htons16(NET_ETH_TYPE_IP);
    a.hlen = 6;
    a.plen = 4;
    a.op = htons16(op);
    memcpy(a.sha, g_cfg.mac, 6);
    a.spa = htonl32(g_cfg.ip);
    if (target_mac) memcpy(a.tha, target_mac, 6);
    else memset(a.tha, 0, 6);
    a.tpa = htonl32(target_ip);
    const u8 *dst = target_mac ? target_mac : g_bcast;
    net_eth_send(dst, NET_ETH_TYPE_ARP, &a, sizeof(a));
    if (op == 1) g_stats.arp_requests++;
}

/* Poll only ARP replies; used while resolving a next-hop inside send path. */
static void net_poll_arp_only(void)
{
    u8 frame[NET_FRAME_MAX];
    u16 len = 0;
    while (e1000_poll(frame, sizeof(frame), &len)) {
        if (len < sizeof(struct eth_hdr)) continue;
        struct eth_hdr *eh = (struct eth_hdr *)frame;
        if (ntohs16(eh->type) == NET_ETH_TYPE_ARP && len >= 14 + sizeof(struct arp_pkt)) {
            struct arp_pkt *a = (struct arp_pkt *)(frame + 14);
            u16 op = ntohs16(a->op);
            u32 spa = ntohl32(a->spa);
            if (op == 2)
                arp_cache_add(spa, a->sha);
        }
    }
}

static int arp_resolve(u32 ip, u8 *mac, u32 timeout_ms)
{
    if (ip == 0xFFFFFFFFu) {
        memcpy(mac, g_bcast, 6);
        return 0;
    }
    if (arp_lookup(ip, mac) == 0) return 0;

    arp_send(1, ip, NULL);
    u64 start = timer_ms();
    while (timer_ms() - start < timeout_ms) {
        net_poll_arp_only();
        if (arp_lookup(ip, mac) == 0)
            return 0;
        task_sleep_ms(10);
    }
    return -1;
}

static void arp_input(const u8 *data, u16 len)
{
    if (len < sizeof(struct arp_pkt)) return;
    struct arp_pkt *a = (struct arp_pkt *)data;
    u16 op = ntohs16(a->op);
    u32 spa = ntohl32(a->spa);
    u32 tpa = ntohl32(a->tpa);

    arp_cache_add(spa, a->sha);

    if (op == 1 && tpa == g_cfg.ip) {
        arp_send(2, spa, a->sha);
        g_stats.arp_replies++;
    } else if (op == 2) {
        g_stats.arp_replies++;
    }
}

int net_ip_send(u32 dst, u8 proto, const void *payload, u16 len)
{
    u8 pkt[NET_FRAME_MAX];
    if ((u16)(20 + len) > sizeof(pkt)) return -1;

    struct ip_hdr *ip = (struct ip_hdr *)pkt;
    memset(ip, 0, 20);
    ip->ver_ihl = 0x45;
    ip->tos = 0;
    ip->total_len = htons16((u16)(20 + len));
    ip->id = htons16((u16)g_ip_id++);
    ip->frag = 0;
    ip->ttl = 64;
    ip->proto = proto;
    ip->src = htonl32(g_cfg.ip);
    ip->dst = htonl32(dst);
    ip->checksum = 0;
    ip->checksum = htons16(net_checksum(ip, 20));
    memcpy(pkt + 20, payload, len);

    u8 mac[6];
    if (arp_resolve(dst, mac, 2000) != 0) {
        kprintf("[net] ARP resolve failed for %s\n", ip_str(dst, NULL));
        return -1;
    }
    int r = net_eth_send(mac, NET_ETH_TYPE_IP, pkt, (u16)(20 + len));
    if (r == 0)
        g_stats.ip_tx++;
    return r;
}

static void icmp_input(u32 src, const u8 *data, u16 len)
{
    if (len < sizeof(struct icmp_hdr)) return;
    struct icmp_hdr *ic = (struct icmp_hdr *)data;
    g_stats.icmp_rx++;

    if (ic->type == 8) { /* echo request */
        u8 reply[NET_FRAME_MAX];
        if (len > sizeof(reply)) len = sizeof(reply);
        memcpy(reply, data, len);
        struct icmp_hdr *ri = (struct icmp_hdr *)reply;
        ri->type = 0;
        ri->checksum = 0;
        ri->checksum = htons16(net_checksum(reply, len));
        net_ip_send(src, NET_IP_PROTO_ICMP, reply, len);
        g_stats.icmp_tx++;
    } else if (ic->type == 0) { /* echo reply */
        if (ntohs16(ic->id) == g_ping_id && ntohs16(ic->seq) == g_ping_seq) {
            g_ping_reply = 1;
            g_ping_rtt = timer_ms();
        }
    }
}

static void udp_input(u32 src, const u8 *data, u16 len)
{
    if (len < sizeof(struct udp_hdr)) return;
    struct udp_hdr *uh = (struct udp_hdr *)data;
    u16 sport = ntohs16(uh->sport);
    u16 dport = ntohs16(uh->dport);
    u16 ulen = ntohs16(uh->len);
    if (ulen < sizeof(struct udp_hdr) || ulen > len) return;
    if (uh->checksum != 0) {
        /* Pseudo-header checksum verification is intentionally omitted here;
         * DHCP and the QEMU slirp DNS replies are accepted. */
    }
    g_stats.udp_rx++;

    if (dport == 68) {
        extern void dhcp_input_packet(const u8 *data, u16 len);
        dhcp_input_packet(data + sizeof(struct udp_hdr), (u16)(ulen - sizeof(struct udp_hdr)));
    } else if (sport == 53) {
        extern void dns_input_packet(const u8 *data, u16 len);
        dns_input_packet(data + sizeof(struct udp_hdr), (u16)(ulen - sizeof(struct udp_hdr)));
    }
}

static void ip_input(const u8 *data, u16 len, u32 *out_src, u8 *out_proto, const u8 **out_payload, u16 *out_len)
{
    *out_payload = NULL;
    if (len < 20) return;
    struct ip_hdr *ip = (struct ip_hdr *)data;
    if ((ip->ver_ihl >> 4) != 4) return;
    u8 ihl = (u8)((ip->ver_ihl & 0x0F) * 4);
    if (ihl < 20 || ihl > len) return;
    u16 total = ntohs16(ip->total_len);
    if (total < ihl || total > len) return;
    if (net_checksum(ip, ihl) != 0) {
        g_stats.drop++;
        return;
    }
    *out_src = ntohl32(ip->src);
    *out_proto = ip->proto;
    *out_payload = data + ihl;
    *out_len = (u16)(total - ihl);
    g_stats.ip_rx++;
}

static void net_receive(const u8 *frame, u16 len)
{
    if (len < 14) return;
    struct eth_hdr *eh = (struct eth_hdr *)frame;
    u16 type = ntohs16(eh->type);
    const u8 *payload = frame + 14;
    u16 plen = (u16)(len - 14);

    if (type == NET_ETH_TYPE_ARP) {
        arp_input(payload, plen);
        return;
    }
    if (type != NET_ETH_TYPE_IP) return;

    u32 src = 0;
    u8 proto = 0;
    const u8 *ip_payload = NULL;
    u16 ip_len = 0;
    ip_input(payload, plen, &src, &proto, &ip_payload, &ip_len);
    if (!ip_payload) return;

    if (proto == NET_IP_PROTO_ICMP) {
        icmp_input(src, ip_payload, ip_len);
    } else if (proto == NET_IP_PROTO_UDP) {
        udp_input(src, ip_payload, ip_len);
    } else if (proto == NET_IP_PROTO_TCP) {
        extern void tcp_input_packet(u32 src, const u8 *data, u16 len);
        tcp_input_packet(src, ip_payload, ip_len);
    }
}

void net_poll(void)
{
    u8 frame[NET_FRAME_MAX];
    u16 len = 0;
    while (e1000_poll(frame, sizeof(frame), &len)) {
        g_stats.rx_packets++;
        g_stats.rx_bytes += len;
        net_receive(frame, len);
        len = 0;
    }
}

/* ---------------- UDP send ---------------- */

int net_udp_send(u16 sport, u16 dport, u32 dst, const void *data, u16 len)
{
    u8 pkt[NET_FRAME_MAX];
    if ((u16)(sizeof(struct udp_hdr) + len) > sizeof(pkt)) return -1;
    struct udp_hdr *uh = (struct udp_hdr *)pkt;
    uh->sport = htons16(sport);
    uh->dport = htons16(dport);
    uh->len = htons16((u16)(sizeof(struct udp_hdr) + len));
    uh->checksum = 0;
    memcpy(pkt + sizeof(struct udp_hdr), data, len);
    return net_ip_send(dst, NET_IP_PROTO_UDP, pkt, (u16)(sizeof(struct udp_hdr) + len));
}

/* ---------------- DHCP ---------------- */

static u8 *dhcp_put_opt(u8 *p, u8 code, u8 len, const void *val)
{
    *p++ = code;
    *p++ = len;
    if (len) {
        memcpy(p, val, len);
        p += len;
    }
    return p;
}

static void dhcp_send(u8 type, u32 req_ip, u32 server_ip)
{
    struct dhcp_pkt d;
    memset(&d, 0, sizeof(d));
    d.op = 1;
    d.htype = 1;
    d.hlen = 6;
    d.xid = htonl32(g_dhcp_xid);
    d.flags = htons16(0x8000);
    memcpy(d.chaddr, g_cfg.mac, 6);
    d.magic = htonl32(DHCP_MAGIC);

    u8 *p = d.opts;
    u8 t = type;
    p = dhcp_put_opt(p, 53, 1, &t);
    const char *host = "xinm";
    p = dhcp_put_opt(p, 12, (u8)strlen(host), host);
    if (req_ip) {
        u32 ip = htonl32(req_ip);
        p = dhcp_put_opt(p, 50, 4, &ip);
    }
    if (server_ip) {
        u32 ip = htonl32(server_ip);
        p = dhcp_put_opt(p, 54, 4, &ip);
    }
    u8 params[4] = {1, 3, 6, 51};
    p = dhcp_put_opt(p, 55, 4, params);
    *p++ = 255;

    net_udp_send(68, 67, 0xFFFFFFFFu, &d, (u16)(sizeof(d) - sizeof(d.opts) + (u32)(p - d.opts)));
}

void dhcp_input_packet(const u8 *data, u16 len)
{
    if (len < 240) return;
    struct dhcp_pkt *d = (struct dhcp_pkt *)data;
    if (d->op != 2) return;
    if (ntohl32(d->xid) != g_dhcp_xid) return;
    if (ntohl32(d->magic) != DHCP_MAGIC) return;

    u8 type = 0;
    u32 mask = 0, gw = 0, dns = 0, server = 0;
    u16 i = 0;
    const u8 *opt = data + 240;
    u16 olen = (u16)(len - 240);
    while (i < olen && opt[i] != 255) {
        u8 code = opt[i++];
        if (code == 0) continue;
        if (i >= olen) break;
        u8 l = opt[i++];
        if ((u16)(i + l) > olen) break;
        if (code == 53 && l >= 1) type = opt[i];
        else if (code == 1 && l >= 4) memcpy(&mask, opt + i, 4);
        else if (code == 3 && l >= 4) memcpy(&gw, opt + i, 4);
        else if (code == 6 && l >= 4) memcpy(&dns, opt + i, 4);
        else if (code == 54 && l >= 4) memcpy(&server, opt + i, 4);
        i += l;
    }
    g_dhcp_type = type;

    if (type == 2) { /* OFFER */
        g_dhcp_offer = ntohl32(d->yiaddr);
        g_dhcp_server = ntohl32(server);
        if (mask) g_dhcp_mask = ntohl32(mask);
        if (gw) g_dhcp_gw = ntohl32(gw);
        if (dns) g_dhcp_dns = ntohl32(dns);
    } else if (type == 5) { /* ACK */
        g_dhcp_offer = ntohl32(d->yiaddr);
        if (mask) g_dhcp_mask = ntohl32(mask);
        if (gw) g_dhcp_gw = ntohl32(gw);
        if (dns) g_dhcp_dns = ntohl32(dns);
    }
}

static int dhcp_wait(u8 want, u32 timeout_ms)
{
    u64 start = timer_ms();
    while (timer_ms() - start < timeout_ms) {
        net_poll();
        if (g_dhcp_type == want) return 0;
        task_sleep_ms(5);
    }
    return -1;
}

int net_dhcp(void)
{
    g_dhcp_offer = 0;
    g_dhcp_server = 0;
    g_dhcp_mask = 0;
    g_dhcp_gw = 0;
    g_dhcp_dns = 0;
    g_dhcp_type = 0;

    kprintf("[net] DHCP DISCOVER\n");
    dhcp_send(1, 0, 0);
    if (dhcp_wait(2, 3000) != 0) {
        kprintf("[net] DHCP no OFFER\n");
        return -1;
    }
    kprintf("[net] DHCP OFFER %s server %s\n",
            ip_str(g_dhcp_offer, NULL), ip_str(g_dhcp_server, NULL));

    g_dhcp_type = 0;
    dhcp_send(3, g_dhcp_offer, g_dhcp_server);
    if (dhcp_wait(5, 3000) != 0) {
        kprintf("[net] DHCP no ACK\n");
        return -1;
    }

    g_cfg.ip = g_dhcp_offer;
    g_cfg.mask = g_dhcp_mask ? g_dhcp_mask : 0xFFFF0000u;
    g_cfg.gateway = g_dhcp_gw ? g_dhcp_gw : 0x0A000202u;
    g_cfg.dns = g_dhcp_dns ? g_dhcp_dns : 0x0A000203u;
    g_cfg.dhcp = 1;
    g_ready = 1;
    kprintf("[net] DHCP ACK ip=%s mask=%s gw=%s dns=%s\n",
            ip_str(g_cfg.ip, NULL), ip_str(g_cfg.mask, NULL),
            ip_str(g_cfg.gateway, NULL), ip_str(g_cfg.dns, NULL));
    return 0;
}

/* ---------------- DNS ---------------- */

static u16 dns_encode_name(u8 *dst, const char *name)
{
    u16 n = 0;
    while (*name) {
        const char *dot = name;
        while (*dot && *dot != '.') dot++;
        u8 l = (u8)(dot - name);
        if (l == 0 || l > 63) return 0;
        dst[n++] = l;
        memcpy(dst + n, name, l);
        n += l;
        if (!*dot) break;
        name = dot + 1;
    }
    dst[n++] = 0;
    return n;
}

int net_dns_resolve(const char *host, u32 *out_ip)
{
    u8 pkt[512];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = (u8)(g_dns_id >> 8);
    pkt[1] = (u8)(g_dns_id & 0xFF);
    pkt[2] = 0x01; pkt[3] = 0x00; /* RD */
    pkt[4] = 0; pkt[5] = 1;
    u16 n = 12;
    n += dns_encode_name(pkt + n, host);
    pkt[n++] = 0; pkt[n++] = 1; /* QTYPE A */
    pkt[n++] = 0; pkt[n++] = 1; /* QCLASS IN */

    g_dns_ok = 0;
    g_dns_answer = 0;
    u32 dns = g_cfg.dns ? g_cfg.dns : 0x0A000203u;
    net_udp_send(40000, 53, dns, pkt, n);

    u64 start = timer_ms();
    while (timer_ms() - start < 4000) {
        net_poll();
        if (g_dns_ok) {
            if (out_ip) *out_ip = g_dns_answer;
            kprintf("[net] DNS %s -> %s\n", host, ip_str(g_dns_answer, NULL));
            return 0;
        }
        task_sleep_ms(5);
    }
    kprintf("[net] DNS %s timeout\n", host);
    return -1;
}

void dns_input_packet(const u8 *data, u16 len)
{
    if (len < 12) return;
    u16 id = ((u16)data[0] << 8) | data[1];
    if (id != g_dns_id) return;
    if (!(data[2] & 0x80)) return;
    u16 qd = ((u16)data[4] << 8) | data[5];
    u16 an = ((u16)data[6] << 8) | data[7];
    u16 off = 12;

    for (u16 i = 0; i < qd; i++) {
        while (off < len) {
            u8 l = data[off];
            if ((l & 0xC0) == 0xC0) { off += 2; break; }
            off += 1 + l;
            if (l == 0) break;
        }
        off += 4;
    }

    for (u16 i = 0; i < an && off + 10 <= len; i++) {
        if ((data[off] & 0xC0) == 0xC0) off += 2;
        else {
            while (off < len) {
                u8 l = data[off];
                off += 1 + l;
                if (l == 0) break;
            }
        }
        if (off + 10 > len) break;
        u16 type = ((u16)data[off] << 8) | data[off + 1];
        u16 cls = ((u16)data[off + 2] << 8) | data[off + 3];
        u16 rdlen = ((u16)data[off + 8] << 8) | data[off + 9];
        off += 10;
        if (type == 1 && cls == 1 && rdlen == 4 && off + 4 <= len) {
            g_dns_answer = ((u32)data[off] << 24) | ((u32)data[off + 1] << 16) |
                           ((u32)data[off + 2] << 8) | data[off + 3];
            g_dns_ok = 1;
            return;
        }
        off += rdlen;
    }
}

/* ---------------- ICMP ping ---------------- */

int net_ping(u32 dst, u32 timeout_ms)
{
    u8 pkt[64];
    struct icmp_hdr *ic = (struct icmp_hdr *)pkt;
    memset(pkt, 0, sizeof(pkt));
    ic->type = 8;
    ic->code = 0;
    ic->id = htons16(g_ping_id);
    ic->seq = htons16(++g_ping_seq);
    for (u32 i = sizeof(struct icmp_hdr); i < 32; i++)
        pkt[i] = (u8)(i & 0xFF);
    ic->checksum = 0;
    ic->checksum = htons16(net_checksum(pkt, 32));

    g_ping_reply = 0;
    g_ping_rtt = timer_ms();
    if (net_ip_send(dst, NET_IP_PROTO_ICMP, pkt, 32) != 0) {
        kprintf("[net] ping %s send failed\n", ip_str(dst, NULL));
        return -1;
    }
    g_stats.icmp_tx++;

    u64 start = timer_ms();
    while (timer_ms() - start < timeout_ms) {
        net_poll();
        if (g_ping_reply) {
            kprintf("[net] ping %s ok rtt=%llu ms\n", ip_str(dst, NULL),
                    (unsigned long long)(g_ping_rtt - start));
            return 0;
        }
        task_sleep_ms(5);
    }
    kprintf("[net] ping %s timeout\n", ip_str(dst, NULL));
    return -1;
}

/* ---------------- TCP client ---------------- */

static int tcp_send_segment(u8 flags, const void *data, u16 len)
{
    u8 seg[NET_FRAME_MAX];
    if ((u16)(20 + len) > sizeof(seg)) return -1;
    struct tcp_hdr *th = (struct tcp_hdr *)seg;
    th->sport = htons16(g_tcp.sport);
    th->dport = htons16(g_tcp.dport);
    th->seq = htonl32(g_tcp.snd_nxt);
    th->ack = htonl32(g_tcp.rcv_nxt);
    th->data_off = (u8)(5 << 4);
    th->flags = flags;
    th->window = htons16(8192);
    th->checksum = 0;
    th->urg = 0;
    if (len) memcpy(seg + 20, data, len);
    th->checksum = htons16(tcp_checksum(g_tcp.sip, g_tcp.dip, seg, (u16)(20 + len)));

    int r = net_ip_send(g_tcp.dip, NET_IP_PROTO_TCP, seg, (u16)(20 + len));
    if (r == 0) {
        g_stats.tcp_tx++;
        if (flags & TCP_SYN) g_tcp.snd_nxt++;
        if (flags & TCP_FIN) g_tcp.snd_nxt++;
        if (len) g_tcp.snd_nxt += len;
    }
    return r;
}

void tcp_input_packet(u32 src, const u8 *data, u16 len)
{
    if (len < 20) return;
    struct tcp_hdr *th = (struct tcp_hdr *)data;
    u16 sport = ntohs16(th->sport);
    u16 dport = ntohs16(th->dport);
    if (dport != g_tcp.sport || sport != g_tcp.dport || src != g_tcp.dip)
        return;

    u8 off = (u8)((th->data_off >> 4) * 4);
    if (off < 20 || off > len) return;
    u32 seq = ntohl32(th->seq);
    u32 ack = ntohl32(th->ack);
    u8 flags = th->flags;
    g_stats.tcp_rx++;

    if (flags & TCP_RST) {
        g_tcp.reset = 1;
        return;
    }
    if (flags & TCP_SYN) {
        if (flags & TCP_ACK) {
            g_tcp.rcv_nxt = seq + 1;
            g_tcp.snd_una = ack;
            g_tcp.state = 2;
            g_tcp.connected = 1;
            tcp_send_segment(TCP_ACK, NULL, 0);
        }
    }

    u16 payload_len = (u16)(len - off);
    if (payload_len) {
        if (seq == g_tcp.rcv_nxt) {
            if (g_tcp.rxlen + payload_len < sizeof(g_tcp.rx)) {
                memcpy(g_tcp.rx + g_tcp.rxlen, data + off, payload_len);
                g_tcp.rxlen += payload_len;
            }
            g_tcp.rcv_nxt += payload_len;
        }
        tcp_send_segment(TCP_ACK, NULL, 0);
    }
    if (flags & TCP_FIN) {
        g_tcp.rcv_nxt = seq + payload_len + 1;
        tcp_send_segment(TCP_ACK, NULL, 0);
        g_tcp.got_fin = 1;
    }
}

static int tcp_connect(u32 dst, u16 port, u32 timeout_ms)
{
    memset(&g_tcp, 0, sizeof(g_tcp));
    g_tcp.sip = g_cfg.ip;
    g_tcp.dip = dst;
    g_tcp.sport = 49152;
    g_tcp.dport = port;
    g_tcp.snd_nxt = 0x12345678u;
    g_tcp.state = 1; /* SYN_SENT */

    for (int attempt = 0; attempt < 3; attempt++) {
        g_tcp.snd_nxt = g_tcp.snd_una = 0x12345678u;
        g_tcp.rcv_nxt = 0;
        if (tcp_send_segment(TCP_SYN, NULL, 0) != 0)
            return -1;
        u64 start = timer_ms();
        while (timer_ms() - start < timeout_ms) {
            net_poll();
            if (g_tcp.connected) return 0;
            if (g_tcp.reset) return -1;
            task_sleep_ms(5);
        }
    }
    return -1;
}

int net_tcp_http_get(u32 dst, u16 port, const char *host, const char *path, char *out, int cap)
{
    char req[512];
    ksnprintf(req, sizeof(req),
              "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: XinM-Net/0.1\r\nConnection: close\r\n\r\n",
              path, host);

    kprintf("[net] TCP connect %s:%u\n", ip_str(dst, NULL), port);
    if (tcp_connect(dst, port, 3000) != 0) {
        kprintf("[net] TCP connect failed\n");
        return -1;
    }
    kprintf("[net] TCP connected, sending %u byte request\n", (unsigned)strlen(req));
    if (tcp_send_segment(TCP_PSH | TCP_ACK, req, (u16)strlen(req)) != 0)
        return -1;

    u64 start = timer_ms();
    while (timer_ms() - start < 5000) {
        net_poll();
        if (g_tcp.rxlen && (g_tcp.got_fin ||
            (g_tcp.rxlen > 5 && memcmp(g_tcp.rx, "HTTP/", 5) == 0))) {
            /* Wait a little longer for the rest of the body if FIN hasn't arrived. */
            if (g_tcp.got_fin) break;
        }
        if (g_tcp.got_fin) break;
        task_sleep_ms(5);
    }

    if (g_tcp.rxlen < sizeof(g_tcp.rx))
        g_tcp.rx[g_tcp.rxlen] = 0;
    int n = (int)(g_tcp.rxlen < (u32)(cap - 1) ? g_tcp.rxlen : (u32)(cap - 1));
    if (out && cap > 0) {
        memcpy(out, g_tcp.rx, n);
        out[n] = 0;
    }
    kprintf("[net] TCP received %u bytes, fin=%u\n", (unsigned)g_tcp.rxlen, g_tcp.got_fin);
    if (g_tcp.rxlen >= 5)
        kprintf("[net] HTTP prefix %02x %02x %02x %02x %02x\n",
                g_tcp.rx[0], g_tcp.rx[1], g_tcp.rx[2], g_tcp.rx[3], g_tcp.rx[4]);
    kprintf("[net] TCP send FIN\n");
    tcp_send_segment(TCP_FIN | TCP_ACK, NULL, 0);
    kprintf("[net] TCP FIN sent\n");
    return n > 0 ? 0 : -1;
}

/* ---------------- stack init and service task ---------------- */

int net_init(void)
{
    memset(&g_cfg, 0, sizeof(g_cfg));
    memset(&g_stats, 0, sizeof(g_stats));
    memset(g_arp, 0, sizeof(g_arp));
    g_ready = 0;

    if (e1000_init() != 0)
        return -1;
    memcpy(g_cfg.mac, e1000_mac(), 6);
    kprintf("[net] stack up, mac=%02x:%02x:%02x:%02x:%02x:%02x\n",
            g_cfg.mac[0], g_cfg.mac[1], g_cfg.mac[2],
            g_cfg.mac[3], g_cfg.mac[4], g_cfg.mac[5]);
    return 0;
}

int net_ready(void) { return g_ready; }
const struct net_config *net_get_config(void) { return &g_cfg; }
const struct net_stats *net_get_stats(void) { return &g_stats; }

void net_task(void *arg)
{
    (void)arg;
    if (net_init() != 0) {
        kprintf("[net] no usable NIC, network task idle\n");
        return;
    }

    if (net_dhcp() != 0) {
        kprintf("[net] DHCP failed, using QEMU static 10.0.2.15\n");
        g_cfg.ip = 0x0A00020Fu;
        g_cfg.mask = 0xFFFF0000u;
        g_cfg.gateway = 0x0A000202u;
        g_cfg.dns = 0x0A000203u;
        g_cfg.dhcp = 0;
        g_ready = 1;
    }

    char ipbuf[16];
    kprintf("[net] config ip=%s gw=%s dns=%s\n",
            ip_str(g_cfg.ip, ipbuf), ip_str(g_cfg.gateway, NULL), ip_str(g_cfg.dns, NULL));

    if (g_cfg.gateway)
        net_ping(g_cfg.gateway, 2000);

    u32 resolved = 0;
    net_dns_resolve("example.com", &resolved);

    char *http = (char *)kmalloc(2048);
    if (http) {
        net_tcp_http_get(0x0A000202u, 8000, "example.com", "/", http, 2048);
        kfree(http);
    }

    kprintf("[net] self-test done: rx=%llu tx=%llu drop=%llu\n",
            (unsigned long long)g_stats.rx_packets,
            (unsigned long long)g_stats.tx_packets,
            (unsigned long long)g_stats.drop);

    while (1) {
        net_poll();
        task_sleep_ms(10);
    }
}
