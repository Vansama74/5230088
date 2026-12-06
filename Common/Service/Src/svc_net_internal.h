/**
 * @file    svc_net_internal.h
 * @brief   svc::Net 与 svc_net_lwip.cpp 之间的内部接口（不对外发布）
 *
 * 只被 Service/Src/svc_net.cpp 与 Service/Src/svc_net_lwip.cpp 包含。
 * M13 ① 类壳收归：lwIP TU 状态收归其内部 NetLwipImpl 实例成员，svc::Net 经
 * 本头声明的转发函数访问，接口签名不变（ISR 锁存豁免清单：无）。
 * 不包含 err_code.h——svc_net_lwip.cpp 同时包含 lwip 头，两套 err_t 冲突；
 * 返回值统一 int32_t，取值为下方具名常量（与 Kernel/Inc/err_code.h 对齐）。
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/* 工程错误码的本地具名引用；值必须与 Kernel/Inc/err_code.h 一致
   （编译期挂钩：svc_net.cpp 内 static_assert 逐条比对） */
#define SVCNET_ERR_NOMEM     (-5) /**< 同 ERR_NOMEM */
#define SVCNET_ERR_IO        (-4) /**< 同 ERR_IO（错误帧已丢弃并归还描述符） */
#define SVCNET_ERR_NOT_FOUND (-7) /**< 同 ERR_NOT_FOUND（环里没有完成帧） */
#define SVCNET_ERR_STATE     (-9) /**< 同 ERR_STATE */

/** @brief 以太网帧缓冲单帧容量，与 hal::EthMac::k_frame_buf_size 一致。 */
#define SVCNET_FRAME_BUF_SIZE (1536U)

/** @brief 创建 netif、配置 MAC 与 IP 参数（svc_net_lwip.cpp 实现）。 */
int32_t svc_net_lwip_create(const uint8_t mac[6], const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]);

/**
 * @brief  取一帧交给 LwIP（主循环调用）。
 * @return true = 本轮环前进了一格（收到/丢弃/交付失败），调用方可继续批量取；
 *         false = 环里没有完成帧（或 MAC 未 setup），本轮批量结束。
 * @note   收包直接落到 pbuf 池缓冲（省一次整帧拷贝）；pbuf 池不足时丢帧并计数，
 *         由上层协议重传。批量的轮数上限由 svc_net.cpp 控制。
 */
bool svc_net_lwip_input(void);

/** @brief LwIP 定时器推进（主循环调用，替代 TCPIP 线程）。 */
void svc_net_lwip_periodic(void);

/** @brief 运行期改 IP/掩码/网关。 */
int32_t svc_net_lwip_set_ip(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]);

/** @brief 读回 IP/掩码/网关。 */
int32_t svc_net_lwip_get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4]);

/** @brief 链路状态通知：置 netif link up/down。 */
void svc_net_lwip_set_link(bool up);

/** @brief 查询 netif 是否 link up。 */
bool svc_net_lwip_link_up(void);

/* ---- UDP（0E IAP 通道，docs/②架构契约/④远程升级协议.md §2.2；NO_SYS=1，回调运行在 poll 上下文） ---- */

typedef void (*svc_net_udp_cb_t)(void *ctx, const uint8_t src_ip[4], uint16_t src_port, const void *buf, uint16_t len);

/** @brief 监听 UDP 端口（幂等：重复 listen 先释放旧 pcb）；回调在 poll 上下文执行。 */
bool svc_net_lwip_udp_listen(uint16_t port, svc_net_udp_cb_t cb, void *ctx);

/** @brief 释放监听 pcb。 */
void svc_net_lwip_udp_close(void);

/** @brief 发送 UDP 数据报；返回 0=OK，负值同 SVCNET_ERR_*。 */
int32_t svc_net_lwip_udp_sendto(const uint8_t dst[4], uint16_t port, const void *buf, uint16_t len);
