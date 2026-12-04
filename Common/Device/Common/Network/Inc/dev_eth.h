/**
 * @file    dev_eth.h
 * @brief   板级以太网策略：MAC 地址来源、启动网口、链路事件与日志
 *
 * 契约（改错静默致现场故障）：① MAC 优先 dev_param.mac，非全 0 才用；
 * 否则由 MCU UID 派生；② 派生规则 mac[0]=(uid[0]&0xFC)|0x02、
 * mac[1..5]=uid[1..5]；③ dev_eth_poll_link() 只允许任务/主循环上下文调用。
 * 详见 docs/02_HAL_BSP接口设计.md §6.3
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "err_code.h"

#ifdef __cplusplus
extern "C" {
#endif
#include "pl_eth.h"

/** @brief 注册 hw_dev initcall：确定 MAC 并调用 pl_eth_setup()。 */
void dev_eth_init(void);

/** @brief 启动 pl_eth 收发并建立 netif（主循环前调用一次）。 */
err_t dev_eth_start(void);

/**
 * @brief  时钟恢复后重建网口（阻塞版；仅保留给非 AO 调用方）。
 * @return ERR_OK；失败返回 pl_eth 的错误码（已打日志）。
 * @note   任务/主循环上下文；AO 路径必须使用 begin/step 分段版本。
 */
err_t dev_eth_restart(void);

/**
 * @brief  分段重建：开始（停 DMA、netif down、准备状态机）。
 * @return ERR_OK / pl_eth 错误码。
 * @note   NetAO RTC 内调用；后续由 dev_eth_restart_step() 每 10ms 推进。
 */
err_t dev_eth_restart_begin(void);

/**
 * @brief  分段重建：推进一步。
 * @return ERR_BUSY=进行中；ERR_OK=完成（netif 已 up）；其它=失败。
 * @note   单次调用内部每步 ≤10ms；无阻塞延时。
 */
err_t dev_eth_restart_step(void);

/** @brief 读回当前 MAC 地址。 */
err_t dev_eth_get_mac(uint8_t mac[6]);

/** @brief 当前链路是否 up（缓存值）。 */
bool dev_eth_link_up(void);

/** @brief 1s 周期调用：pl_eth_poll_link（只发现链路，不执行自愈）。 */
void dev_eth_poll_link(void);

/** @brief 1s 周期健康检查；非 OK 由 NetAO 进入 RESTARTING 分段状态机。 */
pl_eth_health_t dev_eth_health_poll(void);

#ifdef __cplusplus
}
#endif
