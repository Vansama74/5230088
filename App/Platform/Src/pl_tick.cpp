/**
 * @file    pl_tick.cpp
 * @brief   节拍定时器 1MHz 计数、1ms 更新中断与延时；契约见 pl_tick.h
 *
 * 详见 docs/02_HAL_BSP接口设计.md §1.2
 */

#include "pl_tick.h"

#include <stddef.h>

#include "board_pins.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "initcall.h"
#include "pl_irq.h"
#include "pl_sys.h"

#if (BOARD_TICK_TIMER != 6U)
#error "BOARD_TICK_TIMER 仅支持 6（TIM6）"
#endif

static volatile uint32_t s_ms = 0U;         /**< 32 位毫秒，49.7 天回绕 */
static volatile uint32_t s_ms_hi = 0U;      /**< 毫秒高位，ISR 在 s_ms 回绕时累加 */
static pl_tick_cb_t s_ms_cb = NULL;
static pl_tick_delay_fn_t s_delay_delegate = NULL;  /**< pl_delay_ms 委托（App RTOS 注册） */
static bool s_initialized = false;

void pl_tick_init(void)
{
    uint32_t pclk = 0U;
    uint32_t psc = 0U;

    if (s_initialized) {
        return;
    }

    pclk = pl_sys_pclk_hz(0U);
    if (pclk < PL_TICK_TIMER_HZ) {
        return;
    }

    RCC->PB1PCENR |= RCC_PB1Periph_TIM6;
    psc = (pclk / PL_TICK_TIMER_HZ) - 1U;

    TIM6->CTLR1 = 0U;
    TIM6->PSC = (uint16_t)psc;
    TIM6->ATRLR = (uint16_t)(PL_TICK_MS_PERIOD - 1U);
    TIM6->SWEVGR = TIM_UG;
    TIM6->INTFR = (uint16_t)~TIM_UIF;
    TIM6->DMAINTENR |= TIM_UIE;
    TIM6->CTLR1 |= TIM_CEN;

    (void)pl_irq_set_priority((uint16_t)TIM6_IRQn, PL_IRQ_PRIO_TICK);
    (void)pl_irq_enable_irq((uint16_t)TIM6_IRQn);
    s_initialized = true;
}

uint32_t pl_tick_ms(void)
{
    return s_ms;
}

uint64_t pl_tick_ms64(void)
{
    uint32_t ms_first = 0U;
    uint32_t ms_hi = 0U;
    uint32_t ms_second = 0U;

    /* 读到稳定的 (hi, lo)：两次读低 32 位相同才采用，避免回绕撕裂 */
    do {
        ms_first = s_ms;
        ms_hi = s_ms_hi;
        ms_second = s_ms;
    } while (ms_first != ms_second);

    return ((uint64_t)ms_hi << 32) | (uint64_t)ms_second;
}

uint32_t pl_tick_us(void)
{
    uint32_t ms_first = 0U;
    uint32_t ms_second = 0U;
    uint32_t cnt = 0U;

    do {
        ms_first = s_ms;
        cnt = (uint32_t)TIM6->CNT;
        ms_second = s_ms;
    } while (ms_first != ms_second);

    return (ms_first * PL_TICK_MS_PERIOD) + cnt;
}

void pl_delay_us(uint32_t us)
{
    uint32_t start = 0U;
    uint32_t now = 0U;
    uint32_t elapsed = 0U;

    if (us == 0U) {
        return;
    }
    if (us >= PL_TICK_MS_PERIOD) {
        pl_delay_ms((us + PL_TICK_MS_PERIOD - 1U) / PL_TICK_MS_PERIOD);
        return;
    }

    start = (uint32_t)TIM6->CNT;
    do {
        now = (uint32_t)TIM6->CNT;
        elapsed = (now + PL_TICK_MS_PERIOD - start) % PL_TICK_MS_PERIOD;
    } while (elapsed < us);
}

void pl_delay_ms(uint32_t ms)
{
    pl_tick_delay_fn_t delegate = s_delay_delegate;
    uint32_t start = 0U;

    if (ms == 0U) {
        return;
    }

    /* RTOS 接入后（App 注册委托）：让出 CPU，语义由委托实现；
       未注册（裸机/boot/recovery/调度器启动前）：TIM6 忙等 */
    if (delegate != NULL) {
        delegate(ms);
        return;
    }

    start = pl_tick_ms();
    while ((int32_t)(pl_tick_ms() - start) < (int32_t)ms) {
    }
}

void pl_tick_set_delay_delegate(pl_tick_delay_fn_t fn)
{
    s_delay_delegate = fn;
}

err_t pl_tick_register_1ms(pl_tick_cb_t cb)
{
    if (cb == NULL) {
        return ERR_PARAM;
    }
    if (s_ms_cb != NULL) {
        return ERR_BUSY;
    }

    s_ms_cb = cb;
    return ERR_OK;
}

void pl_tick_reconfig(void)
{
    uint32_t pclk = 0U;
    uint32_t psc = 0U;

    if (!s_initialized) {
        return;
    }

    pclk = pl_sys_pclk_hz(0U);
    if (pclk < PL_TICK_TIMER_HZ) {
        return;
    }

    psc = (pclk / PL_TICK_TIMER_HZ) - 1U;

    TIM6->CTLR1 = 0U;
    TIM6->PSC = (uint16_t)psc;
    TIM6->ATRLR = (uint16_t)(PL_TICK_MS_PERIOD - 1U);
    TIM6->SWEVGR = TIM_UG;
    TIM6->INTFR = (uint16_t)~TIM_UIF;
    TIM6->CTLR1 |= TIM_CEN;
}

extern "C" void TIM6_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void TIM6_IRQHandler(void)
{
    if ((TIM6->INTFR & TIM_UIF) != 0U) {
        TIM6->INTFR = (uint16_t)~TIM_UIF;
        s_ms++;
        if (s_ms == 0U) {
            s_ms_hi++;
        }
        if (s_ms_cb != NULL) {
            s_ms_cb();
        }
    }
}

hw_pl_initcall(pl_tick_init);
