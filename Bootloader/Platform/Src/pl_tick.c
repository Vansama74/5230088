/**
 * @file    pl_tick.c
 * @brief   TIM6 1MHz 计数、1ms 更新中断与延时；契约见 pl_tick.h
 *
 * 详见 docs/02_HAL_BSP接口设计.md §1.2
 */

#include "pl_tick.h"

#include <stddef.h>

#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "initcall.h"
#include "pl_sys.h"

static volatile uint32_t s_ms = 0U;
static pl_tick_cb_t s_ms_cb = NULL;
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

    /* TODO(verify): 节拍源固定 TIM6（docs/02 §1.2 的候选之一），
       需确认不被其它模块占用；FreeRTOS 的 SysTick 与本计数器独立 */
    RCC->PB1PCENR |= RCC_PB1Periph_TIM6;
    psc = (pclk / PL_TICK_TIMER_HZ) - 1U;

    TIM6->CTLR1 = 0U;
    TIM6->PSC = (uint16_t)psc;
    TIM6->ATRLR = (uint16_t)(PL_TICK_MS_PERIOD - 1U);
    TIM6->SWEVGR = TIM_UG;
    TIM6->INTFR = (uint16_t)~TIM_UIF;
    TIM6->DMAINTENR |= TIM_UIE;
    TIM6->CTLR1 |= TIM_CEN;

    NVIC_EnableIRQ(TIM6_IRQn);
    s_initialized = true;
}

uint32_t pl_tick_ms(void)
{
    return s_ms;
}

uint64_t pl_tick_ms64(void)
{
    return (uint64_t)s_ms;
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
    uint32_t start = pl_tick_ms();

    while ((int32_t)(pl_tick_ms() - start) < (int32_t)ms) {
    }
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

void TIM6_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

void TIM6_IRQHandler(void)
{
    if ((TIM6->INTFR & TIM_UIF) != 0U) {
        TIM6->INTFR = (uint16_t)~TIM_UIF;
        s_ms++;
        if (s_ms_cb != NULL) {
            s_ms_cb();
        }
    }
}

hw_pl_initcall(pl_tick_init);
