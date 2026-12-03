/*
 * XinM_Kernel - IPv4 network stack public interface
 */
#ifndef XINM_NET_H
#define XINM_NET_H

#include "types.h"

#define NET_ETH_ALEN 6
#define NET_ETH_TYPE_IP   0x0800
#define NET_ETH_TYPE_ARP  0x0806

#define NET_IP_PROTO_ICMP 1
#define NET_IP_PROTO_TCP  6
#define NET_IP_PROTO_UDP  17

struct net_config {
    u8  mac[NET_ETH_ALEN];
    u32 ip;
    u32 mask;
    u32 gateway;
    u32 dns;
    u8  dhcp;
};

struct net_stats {
    u64 rx_packets;
    u64 tx_packets;
    u64 rx_bytes;
    u64 tx_bytes;
    u64 arp_requests;
    u64 arp_replies;
    u64 ip_rx;
    u64 ip_tx;
    u64 icmp_rx;
    u64 icmp_tx;
    u64 udp_rx;
    u64 udp_tx;
    u64 tcp_rx;
    u64 tcp_tx;
    u64 drop;
};

/* Hardware driver (e1000) */
int  e1000_init(void);
int  e1000_send(const void *frame, u16 len);
int  e1000_poll(u8 *buf, u16 cap, u16 *out_len);
int  e1000_link_up(void);
const u8 *e1000_mac(void);

/* Stack */
int  net_init(void);
void net_poll(void);
int  net_ready(void);
const struct net_config *net_get_config(void);
const struct net_stats *net_get_stats(void);

int  net_dhcp(void);
int  net_ping(u32 dst, u32 timeout_ms);
int  net_dns_resolve(const char *host, u32 *out_ip);
int  net_tcp_http_get(u32 dst, u16 port, const char *host, const char *path, char *out, int cap);

/* Kernel network service task */
void net_task(void *arg);

#endif
