/**
 * @file    pl_net_internal.h
 * @brief   pl_net 与 pl_net_adapt 之间的内部接口（不对外发布）
 *
 * 本文件只被 Platform/Src/pl_net.c 与 Platform/Src/pl_net_adapt.c 包含，
 * 不进入 Platform/Inc，不暴露给上层。
 * 注意：不包含 Kernel/Inc/err_code.h——pl_net_adapt.c 同时包含 lwip 头，
 * 两套 err_t 定义冲突；返回值统一用 int32_t，取值与工程 err_t 相同
 * （0 成功，负数 = Kernel/Inc/err_code.h 的枚举值）。
 */

#ifndef PL_NET_INTERNAL_H
#define PL_NET_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

/** @brief 以太网帧缓冲单帧容量，与 pl_eth.h 的 PL_ETH_FRAME_BUF_SIZE 一致
 *  （本头不包含 pl_eth.h，避免工程 err_t 与 LwIP err_t 冲突，故在此定义）。 */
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

#endif /* PL_NET_INTERNAL_H */
