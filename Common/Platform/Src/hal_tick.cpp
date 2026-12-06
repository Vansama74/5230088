/**
 * @file    hal_tick.cpp
 * @brief   hal::Tick 实现 + TIM6 中断入口；pl_tick.cpp 为 C 兼容垫片
 *
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II）、docs/②架构契约/②接口契约.md §1.2
 */

#include "hal_tick.hpp"

#include "board_pins.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_clock.hpp"
#include "hal_irq.hpp"
#include "initcall.h"

#if (BOARD_TICK_TIMER != 6U)
#error "BOARD_TICK_TIMER 仅支持 6（TIM6）"
#endif

namespace hal
{

namespace
{
constexpr std::uint32_t k_timer_hz = 1000000U; /**< 1MHz 计数 */
constexpr std::uint32_t k_ms_period = 1000U;   /**< 1000 计数 = 1ms */
} // namespace

volatile std::uint32_t Tick::s_ms = 0U;
volatile std::uint32_t Tick::s_ms_hi = 0U;
TickCallback Tick::s_cb = nullptr;
TickCallback Tick::s_cb_aux = nullptr;
DelayFn Tick::s_delay_delegate = nullptr;
bool Tick::s_initialized = false;

void Tick::init()
{
    std::uint32_t pclk = 0U;
    std::uint32_t psc = 0U;

    if (s_initialized)
    {
        return;
    }

    pclk = Clock::pclk_hz(Bus::Apb1);
    if (pclk < k_timer_hz)
    {
        return;
    }

    RCC->PB1PCENR |= RCC_PB1Periph_TIM6;
    psc = (pclk / k_timer_hz) - 1U;

    TIM6->CTLR1 = 0U;
    TIM6->PSC = static_cast<std::uint16_t>(psc);
    TIM6->ATRLR = static_cast<std::uint16_t>(k_ms_period - 1U);
    TIM6->SWEVGR = TIM_UG;
    TIM6->INTFR = static_cast<std::uint16_t>(~TIM_UIF);
    TIM6->DMAINTENR |= TIM_UIE;
    TIM6->CTLR1 |= TIM_CEN;

    (void)Irq::set_priority(static_cast<std::uint16_t>(TIM6_IRQn), IrqPrio::Tick);
    (void)Irq::enable_irq(static_cast<std::uint16_t>(TIM6_IRQn));
    s_initialized = true;
}

std::uint32_t Tick::ms()
{
    return s_ms;
}

std::uint64_t Tick::ms64()
{
    std::uint32_t ms_first = 0U;
    std::uint32_t ms_hi = 0U;
    std::uint32_t ms_second = 0U;

    /* 读到稳定的 (hi, lo)：两次读低 32 位相同才采用，避免回绕撕裂 */
    do
    {
        ms_first = s_ms;
        ms_hi = s_ms_hi;
        ms_second = s_ms;
    } while (ms_first != ms_second);

    return (static_cast<std::uint64_t>(ms_hi) << 32) | static_cast<std::uint64_t>(ms_second);
}

std::uint32_t Tick::us()
{
    std::uint32_t ms_first = 0U;
    std::uint32_t ms_second = 0U;
    std::uint32_t cnt = 0U;

    do
    {
        ms_first = s_ms;
        cnt = static_cast<std::uint32_t>(TIM6->CNT);
        ms_second = s_ms;
    } while (ms_first != ms_second);

    return (ms_first * k_ms_period) + cnt;
}

/* mcycle 忙等兜底：TIM6 未初始化时使用（hw initcall 早期，如 ETH 的 initcall
   排在 hal_tick 之前却调用延时）。不依赖任何中断与 TIM6 状态。
   板上实证：initcall_run → dev::Eth::init → hal::EthMac::setup → delay_ms
   因 TIM6 未初始化、s_ms 恒 0 而永久死等（QK 迁移移除 RTOS delegate 后暴露）。 */
static void busy_wait_cycles(std::uint32_t cycles)
{
    const std::uint32_t start = hal::Clock::cycles();

    while (static_cast<std::uint32_t>(hal::Clock::cycles() - start) < cycles)
    {
    }
}

void Tick::delay_us(std::uint32_t us)
{
    std::uint32_t start = 0U;
    std::uint32_t now = 0U;
    std::uint32_t elapsed = 0U;

    if (us == 0U)
    {
        return;
    }
    if (us >= k_ms_period)
    {
        delay_ms((us + k_ms_period - 1U) / k_ms_period);
        return;
    }
    if (!s_initialized)
    {
        busy_wait_cycles(us * (hal::Clock::hclk_hz() / 1000000U));
        return;
    }

    start = static_cast<std::uint32_t>(TIM6->CNT);
    do
    {
        now = static_cast<std::uint32_t>(TIM6->CNT);
        elapsed = (now + k_ms_period - start) % k_ms_period;
    } while (elapsed < us);
}

void Tick::delay_ms(std::uint32_t ms_delay)
{
    DelayFn delegate = s_delay_delegate;
    std::uint32_t start = 0U;

    if (ms_delay == 0U)
    {
        return;
    }

    /* RTOS 接入后（App 注册委托）：让出 CPU；未注册：TIM6 忙等 */
    if (delegate != nullptr)
    {
        delegate(ms_delay);
        return;
    }
    if (!s_initialized)
    {
        /* TIM6 未就绪（hw initcall 早期）：mcycle 忙等，避免 s_ms 恒 0 死等 */
        busy_wait_cycles(ms_delay * (hal::Clock::hclk_hz() / 1000U));
        return;
    }

    start = ms();
    while (static_cast<std::int32_t>(ms() - start) < static_cast<std::int32_t>(ms_delay))
    {
    }
}

void Tick::set_delay_delegate(DelayFn fn)
{
    s_delay_delegate = fn;
}

err_t Tick::register_1ms(TickCallback cb)
{
    if (cb == nullptr)
    {
        return ERR_PARAM;
    }
    if (s_cb != nullptr)
    {
        return ERR_BUSY;
    }

    s_cb = cb;
    return ERR_OK;
}

err_t Tick::register_1ms_aux(TickCallback cb)
{
    if (cb == nullptr)
    {
        return ERR_PARAM;
    }
    if (s_cb_aux != nullptr)
    {
        return ERR_BUSY;
    }

    s_cb_aux = cb;
    return ERR_OK;
}

void Tick::reconfig()
{
    std::uint32_t pclk = 0U;
    std::uint32_t psc = 0U;

    if (!s_initialized)
    {
        return;
    }

    pclk = Clock::pclk_hz(Bus::Apb1);
    if (pclk < k_timer_hz)
    {
        return;
    }

    psc = (pclk / k_timer_hz) - 1U;

    TIM6->CTLR1 = 0U;
    TIM6->PSC = static_cast<std::uint16_t>(psc);
    TIM6->ATRLR = static_cast<std::uint16_t>(k_ms_period - 1U);
    TIM6->SWEVGR = TIM_UG;
    TIM6->INTFR = static_cast<std::uint16_t>(~TIM_UIF);
    TIM6->CTLR1 |= TIM_CEN;
}

void Tick::on_tick_isr()
{
    if ((TIM6->INTFR & TIM_UIF) != 0U)
    {
        TIM6->INTFR = static_cast<std::uint16_t>(~TIM_UIF);
        s_ms++;
        if (s_ms == 0U)
        {
            s_ms_hi++;
        }
        if (s_cb != nullptr)
        {
            s_cb();
        }
        if (s_cb_aux != nullptr)
        {
            s_cb_aux();
        }
    }
}

} // namespace hal

/* C 边界：见 hal_tick.hpp（lwIP 适配层专用） */
extern "C" std::uint32_t hal_tick_ms_c(void)
{
    return hal::Tick::ms();
}

static void hal_tick_initcall(void)
{
    hal::Tick::init();
}

hw_pl_initcall(hal_tick_initcall);

/* TIM6 中断向量（startup C 的向量表引用）：C 链接入口，转发到类 */
extern "C" void TIM6_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void TIM6_IRQHandler(void)
{
    hal::Tick::on_tick_isr();
}
