/**
 * @file    hal_hse_monitor.hpp
 * @brief   HSE 停振恢复状态机（docs/②架构契约/①架构与总规划.md §4.15.4，裁决 #28）
 *
 * M12-c：pl_sys 的停振状态机整体迁入本类，成为 HSE 状态、计数、恢复请求
 * 与状态迁移的唯一软件所有者；hal::ClockTree 只执行受控寄存器操作，
 * hal::Clock 只提供查询。
 * 契约：① service() 主循环毫秒级周期调用，返回本次产生的时钟事件；
 * ② ISR（TIM6 监测回调 / NMI CSS）只读寄存器并锁存标志，切换与恢复全部
 * 在 service() 内完成；③ 调试纪律见 docs/③工程历史/③Agent交接说明.md §3。
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal
{

/** @brief 时钟事件位（service() 返回 / events_take() 取走，可组合）。 */
enum class ClkEvent : std::uint32_t
{
    HseLost = 0x1U,      /**< 进入失效态（或启动兜底后首次上报） */
    HseRecovered = 0x2U, /**< 恢复并回到 HSE-PLL 200MHz */
    ClkChanged = 0x4U,   /**< 实际频率/时钟树发生变化 */
    CssTriggered = 0x8U, /**< CSS 硬件兜底触发（NMI 上报计数） */
};

/** @brief 时钟频率变化回调（任务上下文）：旧值、新值（Hz）。 */
using ClockChangeCb = void (*)(std::uint32_t old_hz, std::uint32_t new_hz);

/** @brief HSE 停振恢复状态机。 */
class HseMonitor final
{
  public:
    /** @brief 状态机状态。 */
    enum class State : std::uint8_t
    {
        Stable = 0U, /**< HSE-PLL 正常运行 */
        Suspect,     /**< 首次检出失效，待主循环落定/采纳 */
        Lost,        /**< 已采纳兜底时钟，按退避周期重试恢复 */
        Recovering,  /**< HSE 已就绪，正在重建 HSE-PLL */
    };

    static HseMonitor &instance();

    /** @brief 注册 TIM6 监测回调并按当前树状态取初始态；幂等。 */
    void init();

    /** @brief 当前状态。 */
    State state() const;

    /** @brief 累计停振次数（每次进入 Lost 状态计一次）。 */
    std::uint32_t lost_count() const;

    /** @brief 主循环周期服务：状态迁移与恢复请求；返回本次产生的时钟事件。 */
    std::uint32_t service();

    /** @brief HSE 已就绪（重试探测成功）：转入 Recovering。 */
    void on_hse_ready();

    /** @brief 取走并清零时钟事件位（hal::Clock::events_take 门面转发）。 */
    std::uint32_t events_take();

    /** @brief HSE 是否处于失效状态（锁存，恢复后清零）。 */
    bool hse_lost() const;

    /** @brief CSS 触发累计次数（NMI 自增，跨复位清零）。 */
    std::uint32_t css_events() const;

    /** @brief 注册时钟变化回调（单槽，hal::Clock::register_change_cb 门面转发）。 */
    err_t register_change_cb(ClockChangeCb cb);

  private:
    HseMonitor() = default;
};

} // namespace hal
