/**
 * @file    hal_hse_monitor.hpp
 * @brief   HSE 停振恢复状态机（docs/②架构契约/①架构与总规划.md §4.15.4，裁决 #28）
 *
 * 契约（改错静默致现场故障）：① service() 主循环毫秒级周期调用，返回本次
 * 产生的时钟事件；② ISR（TIM6 监测回调 / NMI CSS）只读寄存器并锁存标志，
 * 切换与恢复全部在 service() 内完成。
 * M13 ① 类壳收归：文件级状态收归实例成员；ISR 锁存豁免清单见
 * hal_hse_monitor.cpp 文件头。详见 docs/②架构契约/②接口契约.md §2.12
 */

#pragma once

#include <cstdint>

#include "err_code.h"
#include "hal_clk_events.hpp" /* ClkEvent/ClkEvents 定义（轻量头，ao_events.hpp 同源引入） */

namespace hal
{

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
    ClkEvents service();

    /** @brief HSE 已就绪（重试探测成功）：转入 Recovering。 */
    void on_hse_ready();

    /** @brief 取走并清零时钟事件位（hal::Clock::events_take 门面转发）。 */
    ClkEvents events_take();

    /** @brief HSE 是否处于失效状态（锁存，恢复后清零）。 */
    bool hse_lost() const;

    /** @brief CSS 触发累计次数（NMI 自增，跨复位清零）。 */
    std::uint32_t css_events() const;

    /** @brief 注册时钟变化回调（单槽，hal::Clock::register_change_cb 门面转发）。 */
    err_t register_change_cb(ClockChangeCb cb);

    /** @brief NMI 中断入口（C 链接 ISR 转发）：CSS 触发锁存计数与恢复请求。 */
    static void on_nmi();

  private:
    HseMonitor();

    ClkEvents take_events();                     /**< 临界区取走并清零事件位 */
    void latch_lost();                           /**< 首次检出失效：锁存并计一次停振 */
    void notify_changed(std::uint32_t previous); /**< 频率变化后回调注册者（任务上下文） */
    bool try_recover();                          /**< 一次完整恢复尝试 */
    static void monitor_1ms();                   /**< TIM6 1ms 监测回调（ISR） */

    volatile bool hse_lost_{false};          /**< HSE 失效锁存（进入即置，恢复后清；ISR 写） */
    volatile std::uint32_t service_req_{0U}; /**< ISR → 主循环：时钟树变化待处理 */
    volatile std::uint32_t lost_ms_{0U};     /**< 首次检出失效的 tick（ISR 锁存） */
    volatile std::uint32_t css_events_{0U};  /**< CSS 触发累计，仅 NMI 自增 */
    volatile std::uint32_t lost_count_{0U};  /**< 停振次数（锁存上升沿累计，ISR 可写） */
    ClkEvents events_{};                     /**< 时钟事件位，主循环取走 */
    std::uint32_t monitor_ticks_{0U};        /**< 检测节流计数，仅 ISR 访问 */
    bool lost_reported_{false};              /**< 失效事件已上报（恢复后清零） */
    bool hse_pll_mode_{false};               /**< 上次采纳为 HSE-PLL 正常态（ISR 读） */
    bool recovering_{false};                 /**< 重建 HSE-PLL 进行中 */
    std::uint32_t retry_interval_ms_{0U};    /**< 退避重试间隔（初值 k_hse_retry_min_ms，构造函数） */
    std::uint32_t next_retry_ms_{0U};        /**< 下次重试 tick */
    std::uint32_t css_reported_{0U};         /**< 已上报到事件位的 CSS 计数 */
    ClockChangeCb clk_cb_{nullptr};          /**< 频率变化回调（单槽） */
    bool inited_{false};                     /**< 已完成初始化（幂等） */
};

} // namespace hal
