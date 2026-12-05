/**
 * @file    hal_clock.hpp
 * @brief   时钟只读门面：HCLK/PCLK/周期计数/事件/回调（附录卷 II §3.3，裁决 #28）
 *
 * 契约（改错静默致现场故障）：① hclk_hz 返回实测值，非宏常量；② 本类不写
 * 时钟寄存器：寄存器归 hal::ClockTree、状态机归 hal::HseMonitor，本类只做
 * 查询转发；③ 时钟变化回调只由 HseMonitor 在任务上下文同步调用；
 * ④ 事件位由上层周期取走（events_take）。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §3.3 与 §1.1。
 */

#pragma once

#include <cstdint>

#include "err_code.h"
#include "hal_hse_monitor.hpp" /* ClkEvent / ClockChangeCb 定义 */

namespace hal
{

/** @brief 时钟树只读门面（查询与事件）。 */
class Clock final
{
  public:
    /** @brief 当前 HCLK，Hz（实测值）。 */
    static std::uint32_t hclk_hz();

    /** @brief 外设总线时钟：bus 0=APB1、1=APB2，其余返回 0。 */
    static std::uint32_t pclk_hz(std::uint8_t bus);

    /** @brief mcycle 低 32 位（短窗口测量用）。 */
    static std::uint32_t cycles();

    /** @brief 取走并清零时钟事件位（hal::ClkEvent，可组合）。 */
    static std::uint32_t events_take();

    /** @brief 注册频率变化回调（单槽）。 */
    static err_t register_change_cb(ClockChangeCb cb);

    /** @brief HSE 是否处于失效状态（锁存）。 */
    static bool hse_lost();

    /** @brief CSS 触发累计次数。 */
    static std::uint32_t css_events();

    /** @brief CTLR.CSSON 实际状态（读硬件）。 */
    static bool css_enabled();
};

} // namespace hal
