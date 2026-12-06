/**
 * @file    hal_hse_monitor.cpp
 * @brief   hal::HseMonitor 实现：停振检测/自适应/退避恢复状态机 + NMI CSS 兜底
 *
 * M12-c 自 pl_sys.cpp 状态机层迁移：ISR（TIM6 监测回调 / NMI）只读寄存器并
 * 锁存事实，频率自适应、1s→2s 退避重试与恢复全部在主循环 service() 内完成；
 * 寄存器操作一律经 hal::ClockTree（裁决 #28 单一所有权）。
 * M13 ① 类壳收归：文件级状态收归实例成员。
 * ISR 锁存豁免清单：hse_lost_/service_req_/lost_ms_/css_events_/lost_count_
 * 由 TIM6 监测回调或 NMI 写入，保持 volatile 锁存位；monitor_ticks_ 仅 ISR
 * 访问、hse_pll_mode_ 仅 ISR 读（task 写），保持原非 volatile 语义。
 */

#include "hal_hse_monitor.hpp"

#include "ch32v4x7.h"
#include "hal_clock_tree.hpp"
#include "hal_irq.hpp"
#include "hal_tick.hpp"

namespace hal
{

namespace
{

constexpr std::uint32_t k_monitor_period_ms = 100U; /**< 停振检测节流周期（TIM6 1ms 回调计数） */
constexpr std::uint32_t k_hse_retry_min_ms = 1000U; /**< HSE 重试起始间隔 */
constexpr std::uint32_t k_hse_retry_max_ms = 2000U; /**< 重试间隔退避上限 */
constexpr std::uint32_t k_hse_settle_ms = 150U;     /**< 检出失效后等硬件兜底落定的宽限 */

} // namespace

HseMonitor::HseMonitor() : retry_interval_ms_(k_hse_retry_min_ms)
{
}

HseMonitor &HseMonitor::instance()
{
    static HseMonitor inst;
    return inst;
}

ClkEvents HseMonitor::take_events()
{
    const std::uint32_t irq_state = Irq::save();
    const ClkEvents events = events_;

    events_ = ClkEvents{};
    Irq::restore(irq_state);
    return events;
}

/* 首次检出失效：锁存并计一次停振（init 的启动兜底路径除外，与旧语义一致）。 */
void HseMonitor::latch_lost()
{
    if (!hse_lost_)
    {
        hse_lost_ = true;
        lost_ms_ = Tick::ms();
        lost_count_++;
    }
}

/* 频率已更新（ClockTree 缓存为最新值）后通知注册者。
   调用顺序固定：调用方先 hal::Tick::reconfig() 对齐 TIM6 1ms 时基（延时函数依赖
   新频率），再调本函数——App 侧回调此时重算 SysTick CMP（RTOS tick 保持 1kHz）。
   上下文：service()（任务/主循环，中断开启），非 ISR/NMI。 */
void HseMonitor::notify_changed(std::uint32_t previous)
{
    const std::uint32_t now_hz = ClockTree::instance().hclk_hz();

    if ((clk_cb_ != nullptr) && (now_hz != previous))
    {
        clk_cb_(previous, now_hz);
    }
}

/* 运行中 HSE 停振监测：注册为 TIM6 1ms 回调（ISR），每 100ms 检查一次。
   ISR 只「读寄存器 → 锁存标志」，切换时钟与日志全部交主循环 service()。
   判据：正常态「HSE 路径不健康或 SWS 离开 PLL」；自适应态「时钟状态非法或
   签名与已采纳不一致」（硬件改写 SW/PLL 时频率已变，只能重新解码，不能压回）。 */
void HseMonitor::monitor_1ms()
{
    HseMonitor &m = instance();

    m.monitor_ticks_++;
    if (m.monitor_ticks_ < k_monitor_period_ms)
    {
        return;
    }
    m.monitor_ticks_ = 0U;

    if (!ClockTree::instance().initialized())
    {
        return;
    }

    if (m.hse_pll_mode_)
    {
        if (!ClockTree::instance().hse_path_alive() || !ClockTree::instance().sws_pll())
        {
            m.latch_lost(); /* 首次检出立即锁存，不延迟 */
            m.service_req_ = 1U;
            return;
        }
        if (!ClockTree::instance().sig_matches())
        {
            m.service_req_ = 1U;
        }
        return;
    }

    if (!ClockTree::instance().state_ok() || !ClockTree::instance().sig_matches())
    {
        m.service_req_ = 1U;
    }
}

/* 一次完整恢复尝试：HSERDY 就绪 → 先切 HSI 再建 HSE-PLL → 200MHz。
   失败保持/落回 HSI 直连，由调用方安排下次退避重试（不死循环阻塞）。 */
bool HseMonitor::try_recover()
{
    const std::uint32_t previous = ClockTree::instance().hclk_hz();

    if (!ClockTree::instance().hse_start_and_wait())
    {
        return false;
    }
    on_hse_ready();
    if (!ClockTree::instance().rebuild_hse_pll())
    {
        recovering_ = false;
        return false;
    }

    service_req_ = 0U; /* 丢弃恢复过程中 ISR 产生的滞后处理请求 */
    ClockTree::instance().apply_hse_pll_200();
    hse_pll_mode_ = true;
    hse_lost_ = false;
    lost_reported_ = false;
    recovering_ = false;
    retry_interval_ms_ = k_hse_retry_min_ms;
    ClockTree::instance().set_last_error(ERR_OK);
    events_ |= ClkEvent::HseRecovered | ClkEvent::ClkChanged;
    notify_changed(previous);
    return true;
}

void HseMonitor::init()
{
    if (inited_)
    {
        return;
    }
    inited_ = true;

    (void)Tick::register_1ms(&HseMonitor::monitor_1ms); /* 重复注册返回 ERR_BUSY 无害 */

    /* HSI-only 形态（Boot）不建立 HSE，失效锁存保持 false（旧 pl_sys 同语义）；
       HSE-PLL 形态启动兜底失败则进入失效态并安排首次退避重试。 */
    if ((ClockTree::instance().config() == ClockTree::Config::HsePll200) && !ClockTree::instance().hse_pll_healthy())
    {
        hse_lost_ = true; /* 启动兜底：只锁存不计停振次数 */
        lost_ms_ = Tick::ms();
        retry_interval_ms_ = k_hse_retry_min_ms;
        next_retry_ms_ = lost_ms_ + k_hse_retry_min_ms;
    }
}

HseMonitor::State HseMonitor::state() const
{
    if (recovering_)
    {
        return State::Recovering;
    }
    if (!hse_lost_)
    {
        return State::Stable;
    }
    return (service_req_ != 0U) ? State::Suspect : State::Lost;
}

std::uint32_t HseMonitor::lost_count() const
{
    return lost_count_;
}

ClkEvents HseMonitor::service()
{
    if (!inited_)
    {
        return ClkEvents{};
    }
    const std::uint32_t now = Tick::ms();

    /* NMI 侧 CSS 计数变化 → 上报事件（与 HSE_LOST 状态机解耦，多次触发都能看到） */
    if (css_events_ != css_reported_)
    {
        css_reported_ = css_events_;
        events_ |= ClkEvent::CssTriggered;
    }

    if (service_req_ != 0U)
    {
        /* 检出失效后先给硬件兜底一点时间落定（实测数个周期内完成），
           避免固件抢在硬件前面写 SW 造成来回切换；超时仍非法才强制 HSI。 */
        if (!ClockTree::instance().state_ok() &&
            (static_cast<std::int32_t>(now - lost_ms_) < static_cast<std::int32_t>(k_hse_settle_ms)))
        {
            return take_events();
        }
        service_req_ = 0U;
        const ClockTree::AdoptResult adopt = ClockTree::instance().adopt_actual();
        if (adopt.hse_pll_healthy)
        {
            /* 例如恢复流程刚完成、ISR 仍留下一次滞后的处理请求：保持正常态，
               避免把 200MHz 误判为失效态而周期性回退。 */
            hse_pll_mode_ = true;
            hse_lost_ = false;
            lost_reported_ = false;
        }
        else
        {
            hse_pll_mode_ = false;
            if (!ClockTree::instance().hse_path_alive())
            {
                latch_lost();
            }
        }
        events_ |= ClkEvent::ClkChanged;
        notify_changed(adopt.previous_hclk);
    }

    if (hse_pll_mode_ && !hse_lost_)
    {
        return take_events();
    }

    /* 首次进入失效态：上报一次失效事件并安排首次重试 */
    if (hse_lost_ && !lost_reported_)
    {
        lost_reported_ = true;
        events_ |= ClkEvent::HseLost | ClkEvent::ClkChanged;
        retry_interval_ms_ = k_hse_retry_min_ms;
        next_retry_ms_ = now + k_hse_retry_min_ms;
        ClockTree::instance().set_last_error(ERR_IO);
        return take_events();
    }

    if (static_cast<std::int32_t>(now - next_retry_ms_) >= 0)
    {
        next_retry_ms_ = now + retry_interval_ms_;
        if (retry_interval_ms_ < k_hse_retry_max_ms)
        {
            retry_interval_ms_ *= 2U; /* 退避到 2s 上限 */
        }
        if (try_recover())
        {
            lost_reported_ = false;
        }
    }
    return take_events();
}

void HseMonitor::on_hse_ready()
{
    if (hse_lost_)
    {
        recovering_ = true;
    }
}

ClkEvents HseMonitor::events_take()
{
    return take_events();
}

bool HseMonitor::hse_lost() const
{
    return hse_lost_;
}

std::uint32_t HseMonitor::css_events() const
{
    return css_events_;
}

err_t HseMonitor::register_change_cb(ClockChangeCb cb)
{
    if (cb == nullptr)
    {
        return ERR_PARAM;
    }
    if (clk_cb_ != nullptr)
    {
        return ERR_BUSY;
    }
    clk_cb_ = cb;
    return ERR_OK;
}

/* CSS 中断（RM §3.3.6）固定路由到 NMI 向量，无需 PFIC 使能位（RCC_INTR 无 CSSIE）。
   触发时硬件已完成兜底：切 SYSCLK 到 HSI、关 HSE 与 PLL、置 CSSF。ISR 纪律：
   只清 CSSF（同时撤销 NMI 挂起，否则 NMI 反复进入）、计数、置标志，把后续恢复
   交给主循环既有自适应流程；不打印、不分配、不操作网口。 */
void HseMonitor::on_nmi()
{
    if ((RCC->INTR & RCC_CSSF) != 0U)
    {
        RCC->INTR |= RCC_CSSC;
        HseMonitor &m = instance();

        m.css_events_++;
        m.latch_lost();
        m.recovering_ = false;
        m.service_req_ = 1U;
        return;
    }

    /* 其它 NMI 源（向量异常/嵌套溢出）均未使能：保持无动作，避免误清时钟状态 */
}

} // namespace hal

extern "C" void NMI_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void NMI_Handler(void)
{
    hal::HseMonitor::on_nmi();
}
