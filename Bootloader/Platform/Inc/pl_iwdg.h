/**
 * @file    pl_iwdg.h
 * @brief   独立看门狗抽象：LSI 时钟、启动/喂狗/运行查询
 *
 * 契约（改错静默致现场故障）：① IWDG 一旦启动无法软件停止，只能复位整机；
 * ② 喂狗只在主循环（裸机阶段）或最低优先级任务（RTOS 阶段）中执行，禁止在
 * ISR、定时器回调、DMA 回调中喂狗；③ 超时为 LSI 标称值，选型留 ≥2 倍余量。
 * 详见 docs/02_HAL_BSP接口设计.md §1.4
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

#include "err_code.h"

/** @brief 按 LSI 标称频率换算预分频与重装值（仅启动前可调用）。 */
err_t pl_iwdg_config(uint32_t timeout_ms);

/** @brief initcall 入口：以 BOARD_IWDG_TIMEOUT_MS 配置，不启动。 */
void pl_iwdg_init(void);

/** @brief 启动看门狗；启动后不可关闭，只能复位。幂等。 */
err_t pl_iwdg_start(void);

/** @brief 喂狗（重载计数器）。 */
void pl_iwdg_feed(void);

/** @brief 是否已启动（软件记录，复位后自然清零）。 */
bool pl_iwdg_is_running(void);

#ifdef __cplusplus
}
#endif
