/**
 * @file    pl_net.h
 * @brief   LwIP 适配边界：netif 注册/启停、IP 配置、NO_SYS=1 轮询
 *
 * 契约（改错静默致现场故障）：① 本头禁止 LwIP 类型；
 * ② 仅 pl_net_adapt.c 可含 lwip 头；③ Flash 擦写期间不调 pl_net_poll；
 * ④ MAC 在 init 前由 dev::Eth::init 确定，不可改。
 * 详见 docs/②架构契约/②接口契约.md §6.2
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "err_code.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 注册 hw_post initcall（只做注册）；幂等。 */
void pl_net_init(void);

/** @brief 创建 netif 并置 up；幂等。 */
err_t pl_net_up(void);

/** @brief 置 netif down；幂等。 */
err_t pl_net_down(void);

/**
 * @brief 主循环轮询：批量收包（一轮最多 RX 环深度帧）→ ethernetif_input →
 *        sys_check_timeouts。
 * @note  批量取帧是本轮吞吐的关键（2026-11-09）：单轮只取 1 帧时接收上限
 *        1000 帧/s、TCP 发送上限 1 MSS/ms。批量有界，不阻塞、不饿死其它任务。
 */
void pl_net_poll(void);

/** @brief 运行期修改 IP/掩码/网关，立即生效（无需重启 netif）。 */
err_t pl_net_set_ip(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]);

/** @brief 读回当前 IP/掩码/网关。 */
err_t pl_net_get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4]);

/** @brief 当前链路状态（来自 pl_eth）。 */
bool pl_net_link_up(void);

/** @brief 链路状态通知入口：netif up/down 切换；由 dev_eth 链路回调调用。 */
void pl_net_set_link(bool up);

#ifdef __cplusplus
}
#endif

/* ---- UDP 通道（0E IAP，docs/②架构契约/④远程升级协议.md §2.2） ---- */

/** @brief UDP 收包回调：NO_SYS=1 下在 pl_net_poll 上下文执行，只转储不处理。 */
typedef void (*pl_net_udp_rx_cb_t)(void *ctx, const uint8_t src_ip[4], uint16_t src_port,
                                   const void *buf, uint16_t len);

/** @brief 监听 UDP 端口（幂等）；失败返回 false。 */
bool pl_net_udp_listen(uint16_t port, pl_net_udp_rx_cb_t cb, void *ctx);

/** @brief 释放监听 pcb。 */
void pl_net_udp_close(void);

/** @brief 发送 UDP 数据报（≤1472B）。 */
err_t pl_net_udp_sendto(const uint8_t dst[4], uint16_t port, const void *buf, uint16_t len);
