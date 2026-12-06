/**
 * @file    lwipopts.h
 * @brief   LwIP 2.2.1 工程配置：NO_SYS=1 轮询模式，静态 IP，IPv4+ARP+ICMP+TCP+UDP
 *
 * 取舍说明：
 *   - NO_SYS=1：无 TCPIP 线程，主循环 svc::Net::poll() 里跑 ethernetif_input 与
 *     sys_check_timeouts()；sys_now() 由 svc_net_lwip.cpp 提供（hal_tick_ms_c）。
 *   - 协议集：IPv4 + ARP + ICMP + TCP + UDP。TCP/UDP 供 Application 的
 *     链路测试模块（app_net_test.c）使用，DHCP/DNS/IGMP/RAW 仍关闭。
 *   - 校验和：软件计算（CHECKSUM_GEN_* 全开）。CH32 以太网 MAC 有硬件校验和
 *     特性（CHKSUM_CR + 描述符 CIC 位），EVT 例程默认关闭（HARDWARE_CHECKSUM_CONFIG=0），
 *     本轮与 EVT 一致，留待后续实测硬件卸载路径。
 *   - 内存：全部静态，位于 .bss。MEM_SIZE=28KB（TCP 发送 pbuf 从该堆分配）、
 *     PBUF_POOL 8×1536B（RX 零拷贝，2026-11-09 峰值实测 ≤2）、ARP 4 条，栈 4KB 由
 *     链接脚本保证，本层不占堆。2026-11-09 RAM 缩减：MEM 32→28KB、池 16→8、
 *     MEMP_PBUF 16→4、SYS_TIMEOUT 16→6，详见 docs/②架构契约/②接口契约.md §6 与 lwipopts 各行注释。
 *
 * 版本说明：LWIP_DEBUG/LWIP_NOASSERT 在 2.2.x 移入 lwip/debug.h（#ifdef 判定，
 * 此处仍可定义）；LWIP_ACD 默认 (LWIP_AUTOIP || LWIP_DHCP_DOES_ACD_CHECK)，
 * 两者为 0 时自动关闭，core/ipv4/acd.c 不编入。迁移细节见 App/ThirdParty/LwIP/README.md。
 */

#ifndef LWIP_OPTS_H
#define LWIP_OPTS_H

/* ------------------------------ 系统 ------------------------------ */
#define NO_SYS                          1
#define SYS_LIGHTWEIGHT_PROT            0
#define LWIP_NETCONN                    0
#define LWIP_SOCKET                     0
#define LWIP_NETIF_API                  0
#define LWIP_NETIF_LOOPBACK             0
#define LWIP_HAVE_LOOPIF                0
#define LWIP_HAVE_SLIPIF                0
#define LWIP_NETIF_STATUS_CALLBACK      0
#define LWIP_NETIF_LINK_CALLBACK        0
#define LWIP_TCPIP_CORE_LOCKING         0

/* ------------------------------ 协议开关 ------------------------------ */
#define LWIP_IPV4                       1
#define LWIP_IPV6                       0
#define LWIP_ARP                        1
#define LWIP_ETHERNET                   1
#define LWIP_ICMP                       1
#define LWIP_RAW                        0
#define LWIP_UDP                        1
#define LWIP_TCP                        1
#define LWIP_DHCP                       0
#define LWIP_AUTOIP                     0
#define LWIP_IGMP                       0
#define LWIP_DNS                        0
#define LWIP_ALTCP                      0

/* IP 分片与重组：最小内存占用 */
#define IP_REASSEMBLY                   0
#define IP_FRAG                         0

/* 校验和：软件生成与检验（ICMP/ARP/TCP/UDP） */
#define CHECKSUM_GEN_IP                 1
#define CHECKSUM_GEN_ICMP               1
#define CHECKSUM_GEN_UDP                1
#define CHECKSUM_GEN_TCP                1
#define CHECKSUM_CHECK_IP               1
#define CHECKSUM_CHECK_ICMP             1
#define CHECKSUM_CHECK_UDP              1
#define CHECKSUM_CHECK_TCP              1

/* ------------------------------ 内存 ------------------------------ */
#define MEM_ALIGNMENT                   4
/* MEM_SIZE：TCP 发送 pbuf（PBUF_RAM）与 ARP/控制块的堆。2026-11-09 六场景
   峰值实测：TCP 发送洪泛 22 000 B 为最高（16×MSS 发送缓冲在途）；2026-12-02
   风暴加固把 28→32KB，给峰值留约 10KB 余量并覆盖 ARP/ICMP 控制帧。 */
#define MEM_SIZE                        (32 * 1024)
#define MEM_LIBC_MALLOC                 0
#define MEM_USE_POOLS                   0
#define MEMP_OVERFLOW_CHECK             0
#define MEMP_SANITY_CHECK               0
/* MEMP_NUM_PBUF：PBUF_REF/ROM 头部池，实测六场景峰值 0（TCP 全部 COPY 写、
   ARP/ICMP 用 PBUF_RAM），取 4 作最小安全下限（16→4 省 192B）。 */
#define MEMP_NUM_PBUF                   4
#define MEMP_NUM_UDP_PCB                2
#define MEMP_NUM_TCP_PCB                12
#define MEMP_NUM_TCP_PCB_LISTEN         2
/* MEMP_NUM_TCP_SEG：不能小于 TCP_SND_QUEUELEN（32，lwIP init.c 校验），
   实测峰值 14；保持 32 只多 360B，换取洪泛时不会因段池不足返回 ERR_MEM。 */
#define MEMP_NUM_TCP_SEG                32
#define MEMP_NUM_REASSDATA              0
#define MEMP_NUM_FRAG_PBUF              0
#define MEMP_NUM_ARP_QUEUE              4
#define MEMP_NUM_IGMP_GROUP             0
#define MEMP_NUM_NETBUF                 0
#define MEMP_NUM_NETCONN                0
/* MEMP_NUM_SYS_TIMEOUT：TCP 重传/persist、ARP 等定时器池，实测峰值 2
   （连接风暴 12 条 PCB 时也只 2）；2026-12-02 风暴加固取 8，给洪泛/ARP 抖动余量。 */
#define MEMP_NUM_SYS_TIMEOUT            8
/* PBUF_POOL：每帧一个 1536B 池缓冲，只服务 RX。2026-11-09 峰值实测：
   六个压测场景池占用峰值 ≤2；2026-12-02 风暴实测 73k pps 下 8 个池会被突发
   打空，扩到 16 吸收更多在途帧（RAM +12KB）。 */
#define PBUF_POOL_SIZE                  16
#define PBUF_POOL_BUFSIZE               1536
/* 帧尺寸对偶（docs/②架构契约/②接口契约.md §2.9 约束⑦）：与 hal_eth_mac.hpp
   k_frame_buf_size=1536 同源，任一侧改动须同步本断言 */
#if PBUF_POOL_BUFSIZE < 1536
#error "PBUF_POOL_BUFSIZE 必须 >= ETH 帧缓冲 1536（hal_eth_mac.hpp k_frame_buf_size，对偶常量）"
#endif

/* TCP：窗口/发送缓冲各 8×MSS（11680B）。批量收包后一轮可处理多个 ACK，
   2×MSS 的发送缓冲会成为吞吐上限（2026-11-09 实测：2×MSS 时 1 MSS/ms，
   8×MSS + 批量收包后由 CPU/线速决定）。队列长度按 lwIP 规则
   TCP_SND_QUEUELEN >= 2×TCP_SND_BUF/TCP_MSS = 16；TCP_QUEUE_OOSEQ=0
   省内存（乱序段丢弃由对端重传，直连链路无乱序）。 */
#define TCP_MSS                         1460
#define TCP_WND                         (8 * TCP_MSS)
#define TCP_SND_BUF                     (16 * TCP_MSS)
#define TCP_SND_QUEUELEN                32
#define TCP_QUEUE_OOSEQ                 0

/* ARP 表：2026-12-02 风暴加固 4→8 条，容忍多对端/ARP 抖动，避免挤掉网关条目。 */
#define ARP_TABLE_SIZE                  8
#define ARP_QUEUEING                    0

/* ------------------------------ 调试与统计 ------------------------------ */
#define LWIP_DEBUG                      0
#define LWIP_NOASSERT                   0
/* 统计默认关闭：2026-11-09 RAM 缩减测量期间临时开启 LWIP_STATS/MEM_STATS/
   MEMP_STATS 采集 used/max/err 峰值（+312B .bss），测量结束已恢复 0。 */
#define LWIP_STATS                      0
#define LWIP_STATS_DISPLAY              0

#endif /* LWIP_OPTS_H */
