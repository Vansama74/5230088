/**
 * @file    hal_iwdg.hpp
 * @brief   独立看门狗类：LSI 时钟、启动/喂狗/运行查询（C++ 类接口）
 *
 * 契约（改错静默致现场故障）：① IWDG 一旦启动无法软件停止，只能复位整机；
 * ② 喂狗只在主循环（裸机阶段）或最低优先级任务（至少优先级线程）中执行，
 * 禁止在 ISR、定时器回调、DMA 回调中喂狗；③ 超时为 LSI 标称值，选型留
 * ≥2 倍余量。
 * 详见 docs/02_HAL_BSP接口设计.md §1.4
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal {

/** @brief CH32V407 独立看门狗（LSI 40kHz，最大约 26.2s）。 */
class Iwdg final {
public:
    /** @brief 按 LSI 标称频率换算预分频与重装值（仅启动前可调用）。 */
    static err_t config(std::uint32_t timeout_ms);

    /** @brief hw_dev initcall：以 BOARD_IWDG_TIMEOUT_MS 配置，不启动。 */
    static void init();

    /** @brief 启动看门狗；启动后不可关闭，只能复位。幂等。 */
    static err_t start();

    /** @brief 喂狗（重载计数器）。禁止在 ISR 中调用。 */
    static void feed();

    /** @brief 是否已启动（软件记录，复位后自然清零）。 */
    static bool is_running();
};

} // namespace hal
