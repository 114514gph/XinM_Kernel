# XinM_Kernel 网络层（x86_64）

日期：2026-12-03
状态：已实现并通过 QEMU/e1000 端到端实测。

## 已实现

- Intel 82540EM (`e1000`) PCI 驱动，MMIO BAR0，32×RX / 32×TX 描述符环，轮询收包。
- Ethernet II 收发，ARP 请求/应答与 8 项 ARP 缓存。
- IPv4 头校验、TTL、协议分发；ICMP echo 请求/应答与 `net ping`。
- UDP 收发；DHCP 客户端（DISCOVER/OFFER/REQUEST/ACK）；DNS A 记录查询。
- 最小 TCP 客户端：三次握手、PSH/ACK 发送、按序收包、ACK、FIN；用于 HTTP GET 自测。
- 内核网络服务任务 `netd`，优先级 4，持续轮询 RX。
- 用户态 `SYS_NETINFO` 与 Shell `net` 命令，可查看 MAC/IP/网关/DNS/收发统计。

## 实测记录

QEMU 命令：

```
qemu-system-x86_64 -machine q35 -cpu max -m 1024 \
  -netdev user,id=n0 -device e1000,netdev=n0 \
  -drive if=virtio,format=raw,file=esp-x64.img \
  -drive if=virtio,format=raw,file=data.img
```

串口关键日志：

```
[net] e1000 at PCI 00:02.0 BAR=c1080000 MAC=52:54:00:12:34:56
[net] e1000 link up
[net] DHCP OFFER 10.0.2.15 server 10.0.2.2
[net] DHCP ACK ip=10.0.2.15 mask=255.255.255.0 gw=10.0.2.2 dns=10.0.2.3
[net] ping 10.0.2.2 ok rtt=0 ms
[net] DNS example.com -> 172.66.147.243
[net] TCP connect 10.0.2.2:8000
[net] TCP connected, sending 82 byte request
[net] TCP received 1244 bytes, fin=1
[net] HTTP prefix 48 54 54 50 2f
[net] self-test done: rx=9 tx=13 drop=0
```

Shell：

```
XinM> net
net: up (DHCP)
  mac     52:54:00:12:34:56
  ip      10.0.2.15
  gateway 10.0.2.2
  dns     10.0.2.3
  rx/tx   9/12 packets, 2361/1235 bytes
  drop    0
```

## 边界

- 目前只接入 x86_64；i686 / ARM64 仍返回 `ENOSYS`，后续补 PCI/mmio 映射与 virtio-net。
- 单网卡、单 TCP 连接；TCP 只有停止等待式最小实现，无 SACK、窗口缩放、拥塞控制。
- 没有 socket 层/文件描述符接口；Shell 只能看状态，应用还不能直接 `connect()`。
- 没有 IPv6、分片重组、防火墙、NAT。
- 缓冲区为固定 32 个 RX/TX 描述符 + 4 KiB TCP 接收缓冲，统计已暴露；后续按 `NETWORK_BUFFER.md` 做自适应。

## 下一阶段

1. `socket/connect/send/recv/close` 系统调用与 fd 表。
2. TCP 重传、乱序缓存、窗口自适应。
3. i686 e1000 与 ARM64 virtio-net。
4. KDE KIO http/https 实测，接到同一网络层。
