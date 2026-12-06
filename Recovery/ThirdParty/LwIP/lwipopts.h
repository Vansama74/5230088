/**
 * @file    lwipopts.h
 * @brief   LwIP 2.2.1 工程配置：NO_SYS=1 轮询模式，静态 IP，仅 ICMP/ARP
 *
 * 取舍说明：
 *   - NO_SYS=1：无 TCPIP 线程，主循环 svc::Net::poll() 里跑 ethernetif_input 与
 *     sys_check_timeouts()；sys_now() 由 svc_net_lwip.cpp 提供（hal_tick_ms_c）。
 *   - 仅 IPv4 + ICMP + ARP：本轮目标只响应 ping；TCP/UDP/DHCP/DNS/IGMP 全部关闭，
 *     对应源文件未编入工程，待 TCP 业务阶段再开启并补文件。
 *   - 校验和：软件计算（CHECKSUM_GEN_* 全开）。CH32 以太网 MAC 有硬件校验和
 *     特性（CHKSUM_CR + 描述符 CIC 位），EVT 例程默认关闭（HARDWARE_CHECKSUM_CONFIG=0），
 *     本轮与 EVT 一致，留待后续实测硬件卸载路径。
 *   - 内存：全部静态，位于 .bss。MEM_SIZE=8KB、PBUF_POOL 16×1536B、ARP 8 条，
 *     栈 4KB 由链接脚本保证，本层不占堆。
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
/* 0E IAP 通道（2026-12-04 M4'）：UDP 10011；与 App 的差异收敛为 TCP-only */
#define LWIP_TCP                        0
#define LWIP_DHCP                       0
#define LWIP_AUTOIP                     0
#define LWIP_IGMP                       0
#define LWIP_DNS                        0
#define LWIP_ALTCP                      0

/* IP 分片与重组：最小内存占用 */
#define IP_REASSEMBLY                   0
#define IP_FRAG                         0

/* 校验和：软件生成与检验（ICMP/ARP 最小闭环） */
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
#define MEM_SIZE                        (8 * 1024)
#define MEM_LIBC_MALLOC                 0
#define MEM_USE_POOLS                   0
#define MEMP_OVERFLOW_CHECK             0
#define MEMP_SANITY_CHECK               0
#define MEMP_NUM_PBUF                   8
#define MEMP_NUM_UDP_PCB                2
#define MEMP_NUM_TCP_PCB                0
#define MEMP_NUM_TCP_PCB_LISTEN         0
#define MEMP_NUM_TCP_SEG                0
#define MEMP_NUM_REASSDATA              0
#define MEMP_NUM_FRAG_PBUF              0
#define MEMP_NUM_ARP_QUEUE              4
#define MEMP_NUM_IGMP_GROUP             0
#define MEMP_NUM_NETBUF                 0
#define MEMP_NUM_NETCONN                0
#define MEMP_NUM_SYS_TIMEOUT            8
#define PBUF_POOL_SIZE                  16
#define PBUF_POOL_BUFSIZE               1536
/* 帧尺寸对偶（docs/②架构契约/②接口契约.md §2.9 约束⑦）：与 hal_eth_mac.hpp
   k_frame_buf_size=1536 同源，任一侧改动须同步本断言 */
#if PBUF_POOL_BUFSIZE < 1536
#error "PBUF_POOL_BUFSIZE 必须 >= ETH 帧缓冲 1536（hal_eth_mac.hpp k_frame_buf_size，对偶常量）"
#endif

/* ARP 表：最小 4 条足够 ping 单台主机 */
#define ARP_TABLE_SIZE                  8
#define ARP_QUEUEING                    0

/* ------------------------------ 调试与统计 ------------------------------ */
#define LWIP_DEBUG                      0
#define LWIP_NOASSERT                   0
#define LWIP_STATS                      0
#define LWIP_STATS_DISPLAY              0

#endif /* LWIP_OPTS_H */
