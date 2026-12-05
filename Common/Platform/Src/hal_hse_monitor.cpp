/**
 * @file    hal_hse_monitor.cpp
 * @brief   hal::HseMonitor 实现：停振检测/自适应/退避恢复状态机 + NMI CSS 兜底
 *
 * M12-c 自 pl_sys.cpp 状态机层迁移：ISR（TIM6 监测回调 / NMI）只读寄存器并
 * 锁存事实，频率自适应、1s→2s 退避重试与恢复全部在主循环 service() 内完成；
 * 寄存器操作一律经 hal::ClockTree（裁决 #28 单一所有权）。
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

volatile bool s_hse_lost = false;          /**< HSE 失效锁存（进入即置，恢复后清） */
volatile std::uint32_t s_service_req = 0U; /**< ISR → 主循环：时钟树变化待处理 */
volatile std::uint32_t s_lost_ms = 0U;     /**< 首次检出失效的 tick */
volatile std::uint32_t s_css_events = 0U;  /**< CSS 触发累计，仅 NMI 自增 */
volatile std::uint32_t s_lost_count = 0U;  /**< 停振次数（锁存上升沿累计，ISR 可写） */
std::uint32_t s_events = 0U;               /**< 时钟事件位，主循环取走 */
std::uint32_t s_monitor_ticks = 0U;        /**< 检测节流计数，仅 ISR 访问 */
bool s_lost_reported = false;              /**< 失效事件已上报（恢复后清零） */
bool s_hse_pll_mode = false;               /**< 上次采纳为 HSE-PLL 正常态 */
bool s_recovering = false;                 /**< 重建 HSE-PLL 进行中 */
std::uint32_t s_retry_interval_ms = k_hse_retry_min_ms;
std::uint32_t s_next_retry_ms = 0U;
std::uint32_t s_css_reported = 0U; /**< 已上报到事件位的 CSS 计数 */
ClockChangeCb s_clk_cb = nullptr;
bool s_inited = false;

std::uint32_t take_events()
{
    const std::uint32_t irq_state = Irq::save();
    const std::uint32_t events = s_events;

    s_events = 0U;
    Irq::restore(irq_state);
    return events;
}

/* 首次检出失效：锁存并计一次停振（init 的启动兜底路径除外，与旧语义一致）。 */
void latch_lost()
{
    if (!s_hse_lost)
    {
        s_hse_lost = true;
        s_lost_ms = Tick::ms();
        s_lost_count++;
    }
}

/* 频率已更新（ClockTree 缓存为最新值）后通知注册者。
   调用顺序固定：调用方先 hal::Tick::reconfig() 对齐 TIM6 1ms 时基（延时函数依赖
   新频率），再调本函数——App 侧回调此时重算 SysTick CMP（RTOS tick 保持 1kHz）。
   上下文：service()（任务/主循环，中断开启），非 ISR/NMI。 */
void notify_changed(std::uint32_t previous)
{
    const std::uint32_t now_hz = ClockTree::instance().hclk_hz();

    if ((s_clk_cb != nullptr) && (now_hz != previous))
    {
        s_clk_cb(previous, now_hz);
    }
}

/* 运行中 HSE 停振监测：注册为 TIM6 1ms 回调（ISR），每 100ms 检查一次。
   ISR 只「读寄存器 → 锁存标志」，切换时钟与日志全部交主循环 service()。
   判据：正常态「HSE 路径不健康或 SWS 离开 PLL」；自适应态「时钟状态非法或
   签名与已采纳不一致」（硬件改写 SW/PLL 时频率已变，只能重新解码，不能压回）。 */
void monitor_1ms()
{
    s_monitor_ticks++;
    if (s_monitor_ticks < k_monitor_period_ms)
    {
        return;
    }
    s_monitor_ticks = 0U;

    if (!ClockTree::instance().initialized())
    {
        return;
    }

    if (s_hse_pll_mode)
    {
        if (!ClockTree::instance().hse_path_alive() || !ClockTree::instance().sws_pll())
        {
            latch_lost(); /* 首次检出立即锁存，不延迟 */
            s_service_req = 1U;
            return;
        }
        if (!ClockTree::instance().sig_matches())
        {
            s_service_req = 1U;
        }
        return;
    }

    if (!ClockTree::instance().state_ok() || !ClockTree::instance().sig_matches())
    {
        s_service_req = 1U;
    }
}

/* 一次完整恢复尝试：HSERDY 就绪 → 先切 HSI 再建 HSE-PLL → 200MHz。
   失败保持/落回 HSI 直连，由调用方安排下次退避重试（不死循环阻塞）。 */
bool try_recover()
{
    const std::uint32_t previous = ClockTree::instance().hclk_hz();

    if (!ClockTree::instance().hse_start_and_wait())
    {
        return false;
    }
    HseMonitor::instance().on_hse_ready();
    if (!ClockTree::instance().rebuild_hse_pll())
    {
        s_recovering = false;
        return false;
    }

    s_service_req = 0U; /* 丢弃恢复过程中 ISR 产生的滞后处理请求 */
    ClockTree::instance().apply_hse_pll_200();
    s_hse_pll_mode = true;
    s_hse_lost = false;
    s_lost_reported = false;
    s_recovering = false;
    s_retry_interval_ms = k_hse_retry_min_ms;
    ClockTree::instance().set_last_error(ERR_OK);
    s_events |= static_cast<std::uint32_t>(ClkEvent::HseRecovered) | static_cast<std::uint32_t>(ClkEvent::ClkChanged);
    notify_changed(previous);
    return true;
}

} // namespace

HseMonitor &HseMonitor::instance()
{
    static HseMonitor inst;
    return inst;
}

void HseMonitor::init()
{
    if (s_inited)
    {
        return;
    }
    s_inited = true;

    (void)Tick::register_1ms(monitor_1ms); /* 重复注册返回 ERR_BUSY 无害 */

    /* HSI-only 形态（Boot）不建立 HSE，失效锁存保持 false（旧 pl_sys 同语义）；
       HSE-PLL 形态启动兜底失败则进入失效态并安排首次退避重试。 */
    if ((ClockTree::instance().config() == ClockTree::Config::HsePll200) && !ClockTree::instance().hse_pll_healthy())
    {
        s_hse_lost = true; /* 启动兜底：只锁存不计停振次数 */
        s_lost_ms = Tick::ms();
        s_retry_interval_ms = k_hse_retry_min_ms;
        s_next_retry_ms = s_lost_ms + k_hse_retry_min_ms;
    }
}

HseMonitor::State HseMonitor::state() const
{
    if (s_recovering)
    {
        return State::Recovering;
    }
    if (!s_hse_lost)
    {
        return State::Stable;
    }
    return (s_service_req != 0U) ? State::Suspect : State::Lost;
}

std::uint32_t HseMonitor::lost_count() const
{
    return s_lost_count;
}

std::uint32_t HseMonitor::service()
{
    if (!s_inited)
    {
        return 0U;
    }
    const std::uint32_t now = Tick::ms();

    /* NMI 侧 CSS 计数变化 → 上报事件（与 HSE_LOST 状态机解耦，多次触发都能看到） */
    if (s_css_events != s_css_reported)
    {
        s_css_reported = s_css_events;
        s_events |= static_cast<std::uint32_t>(ClkEvent::CssTriggered);
    }

    if (s_service_req != 0U)
    {
        /* 检出失效后先给硬件兜底一点时间落定（实测数个周期内完成），
           避免固件抢在硬件前面写 SW 造成来回切换；超时仍非法才强制 HSI。 */
        if (!ClockTree::instance().state_ok() &&
            (static_cast<std::int32_t>(now - s_lost_ms) < static_cast<std::int32_t>(k_hse_settle_ms)))
        {
            return take_events();
        }
        s_service_req = 0U;
        const ClockTree::AdoptResult adopt = ClockTree::instance().adopt_actual();
        if (adopt.hse_pll_healthy)
        {
            /* 例如恢复流程刚完成、ISR 仍留下一次滞后的处理请求：保持正常态，
               避免把 200MHz 误判为失效态而周期性回退。 */
            s_hse_pll_mode = true;
            s_hse_lost = false;
            s_lost_reported = false;
        }
        else
        {
            s_hse_pll_mode = false;
            if (!ClockTree::instance().hse_path_alive())
            {
                latch_lost();
            }
        }
        s_events |= static_cast<std::uint32_t>(ClkEvent::ClkChanged);
        notify_changed(adopt.previous_hclk);
    }

    if (s_hse_pll_mode && !s_hse_lost)
    {
        return take_events();
    }

    /* 首次进入失效态：上报一次失效事件并安排首次重试 */
    if (s_hse_lost && !s_lost_reported)
    {
        s_lost_reported = true;
        s_events |= static_cast<std::uint32_t>(ClkEvent::HseLost) | static_cast<std::uint32_t>(ClkEvent::ClkChanged);
        s_retry_interval_ms = k_hse_retry_min_ms;
        s_next_retry_ms = now + k_hse_retry_min_ms;
        ClockTree::instance().set_last_error(ERR_IO);
        return take_events();
    }

    if (static_cast<std::int32_t>(now - s_next_retry_ms) >= 0)
    {
        s_next_retry_ms = now + s_retry_interval_ms;
        if (s_retry_interval_ms < k_hse_retry_max_ms)
        {
            s_retry_interval_ms *= 2U; /* 退避到 2s 上限 */
        }
        if (try_recover())
        {
            s_lost_reported = false;
        }
    }
    return take_events();
}

void HseMonitor::on_hse_ready()
{
    if (s_hse_lost)
    {
        s_recovering = true;
    }
}

std::uint32_t HseMonitor::events_take()
{
    return take_events();
}

bool HseMonitor::hse_lost() const
{
    return s_hse_lost;
}

std::uint32_t HseMonitor::css_events() const
{
    return s_css_events;
}

err_t HseMonitor::register_change_cb(ClockChangeCb cb)
{
    if (cb == nullptr)
    {
        return ERR_PARAM;
    }
    if (s_clk_cb != nullptr)
    {
        return ERR_BUSY;
    }
    s_clk_cb = cb;
    return ERR_OK;
}

/* CSS 中断（RM §3.3.6）固定路由到 NMI 向量，无需 PFIC 使能位（RCC_INTR 无 CSSIE）。
   触发时硬件已完成兜底：切 SYSCLK 到 HSI、关 HSE 与 PLL、置 CSSF。ISR 纪律：
   只清 CSSF（同时撤销 NMI 挂起，否则 NMI 反复进入）、计数、置标志，把后续恢复
   交给主循环既有自适应流程；不打印、不分配、不操作网口。 */
extern "C" void NMI_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void NMI_Handler(void)
{
    if ((RCC->INTR & RCC_CSSF) != 0U)
    {
        RCC->INTR |= RCC_CSSC;
        s_css_events++;
        latch_lost();
        s_recovering = false;
        s_service_req = 1U;
        return;
    }

    /* 其它 NMI 源（向量异常/嵌套溢出）均未使能：保持无动作，避免误清时钟状态 */
}

} // namespace hal
