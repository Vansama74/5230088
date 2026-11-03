/**
 * @file    pl_net.h
 * @brief   LwIP 适配边界：netif 注册/启停、IP 配置、NO_SYS=1 轮询
 *
 * 契约（改错静默致现场故障）：① 本头文件不得出现 LwIP 类型（只有
 * Platform/Src/pl_net_adapt.c 可包含 lwip 头文件）；② Flash 擦写期间不调用
 * pl_net_poll()，丢包由上层重传；③ MAC 地址在 pl_net_init() 前由 dev_eth_init()
 * 确定，此后不可改。
 * 详见 docs/02_HAL_BSP接口设计.md §6.2
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "err_code.h"

/** @brief 注册 hw_post initcall（只做注册）；幂等。 */
void pl_net_init(void);

/** @brief 创建 netif 并置 up；幂等。 */
err_t pl_net_up(void);

/** @brief 置 netif down；幂等。 */
err_t pl_net_down(void);

/** @brief 主循环轮询：pl_eth 收包 → ethernetif_input → sys_check_timeouts。 */
void pl_net_poll(void);

/** @brief 运行期修改 IP/掩码/网关，立即生效（无需重启 netif）。 */
err_t pl_net_set_ip(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]);

/** @brief 读回当前 IP/掩码/网关。 */
err_t pl_net_get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4]);

/** @brief 当前链路状态（来自 pl_eth）。 */
bool pl_net_link_up(void);

/** @brief 链路状态通知入口：netif up/down 切换；由 dev_eth 链路回调调用。 */
void pl_net_set_link(bool up);
