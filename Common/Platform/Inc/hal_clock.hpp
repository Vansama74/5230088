/**
 * @file    hal_clock.hpp
 * @brief   时钟树门面对象：HCLK/PCLK 查询、周期计数、时钟事件与变化回调
 *
 * 契约（改错静默致现场故障）：① hclk_hz 返回实测值，非宏常量；② 时钟变化回调
 * 只由 pl_sys 在任务上下文同步调用；③ 事件位只由上层周期取走（events_take）；
 * ④ 本类不写时钟寄存器，时钟管理仍在 pl_sys（后续里程碑迁入）。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §3.3、docs/②架构契约/②接口契约.md §1.1
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal {

/** @brief 时钟频率变化回调（任务上下文）：旧值、新值（Hz）。 */
using ClockChangeCb = void (*)(std::uint32_t old_hz, std::uint32_t new_hz);

/** @brief 时钟树只读门面。 */
class Clock final {
public:
    /** @brief 当前 HCLK，Hz（实测值）。 */
    static std::uint32_t hclk_hz();

    /** @brief 外设总线时钟：bus 0=APB1、1=APB2，其余返回 0。 */
    static std::uint32_t pclk_hz(std::uint8_t bus);

    /** @brief mcycle 低 32 位（短窗口测量用）。 */
    static std::uint32_t cycles();

    /** @brief 取走并清零时钟事件位（PL_SYS_EV_*）。 */
    static std::uint32_t events_take();

    /** @brief 注册频率变化回调（单槽）。 */
    static err_t register_change_cb(ClockChangeCb cb);

    /** @brief HSE 是否处于失效状态。 */
    static bool hse_lost();

    /** @brief CSS 触发累计次数。 */
    static std::uint32_t css_events();
};

} // namespace hal
