/**
 * @file    pl_net_internal.h
 * @brief   pl_net 与 pl_net_adapt 之间的内部接口（不对外发布）
 *
 * 只被 Platform/Src/pl_net.c 与 Platform/Src/pl_net_adapt.c 包含。
 * 不包含 err_code.h——pl_net_adapt.c 同时包含 lwip 头，两套 err_t 冲突；
 * 返回值统一 int32_t，取值为下方具名常量（与 err_code.h 枚举值对齐）。
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

/* 工程错误码的本地具名引用；值必须与 Kernel/Inc/err_code.h 一致 */
#define PL_NET_ERR_NOMEM    (-5)    /**< 同 ERR_NOMEM */
#define PL_NET_ERR_STATE    (-9)    /**< 同 ERR_STATE */

/** @brief 以太网帧缓冲单帧容量，与 pl_eth.h 的 PL_ETH_FRAME_BUF_SIZE 一致。 */
#define PL_NET_FRAME_BUF_SIZE (1536U)

/** @brief 创建 netif、配置 MAC 与 IP 参数（pl_net_adapt.c 实现）。 */
int32_t pl_net_adapt_create(const uint8_t mac[6], const uint8_t ip[4],
                            const uint8_t mask[4], const uint8_t gw[4]);

/** @brief 把收到的帧交给 LwIP（主循环调用）。 */
void pl_net_adapt_input(void);

/** @brief LwIP 定时器推进（主循环调用，替代 TCPIP 线程）。 */
void pl_net_adapt_periodic(void);

/** @brief 运行期改 IP/掩码/网关。 */
int32_t pl_net_adapt_set_ip(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]);

/** @brief 读回 IP/掩码/网关。 */
int32_t pl_net_adapt_get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4]);

/** @brief 链路状态通知：置 netif link up/down。 */
void pl_net_adapt_set_link(bool up);

/** @brief 查询 netif 是否 link up。 */
bool pl_net_adapt_link_up(void);
