/**
 * @file    pl_sys.c
 * @brief   25MHz HSE → 400MHz SYSPLL → HCLK 200MHz；契约见 pl_sys.h
 *
 * PLL 参数取自 WCH EVT V1.0.0 system_ch32v4x7.c 的 400MHz/200MHz HSE 配置，
 * 尚未用频率计与 RM 交叉核对，见下方 TODO(verify)。
 * 详见 docs/02_HAL_BSP接口设计.md §1.1
 */

#include "pl_sys.h"

#include <stddef.h>

#include "board_config.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "core_clk.h"
#include "initcall.h"

#define HSE_STARTUP_LOOP    (0x6000U)       /**< 与 EVT HSE_STARTUP_TIMEOUT 同值 */
#define PLL_STARTUP_LOOP    (0x10000U)
#define FLASH_KEY1          (0x45670123U)
#define FLASH_KEY2          (0xCDEF89ABU)
#define FLASH_FAST_LOCK     (0x00008080U)   /**< FAST_LOCK | LOCK，见 EVT 时钟配置 */

/* TODO(verify): UID 基址按 CH32V307 惯例取 0x1FFFF7E8，需 RM/实测确认 */
#define UID_BASE            (0x1FFFF7E8U)

static uint32_t s_sysclk_hz = CORE_HSI_HZ;
static uint32_t s_pclk1_hz = CORE_HSI_HZ;
static uint32_t s_pclk2_hz = CORE_HSI_HZ;
static err_t s_last_error = ERR_OK;
static bool s_initialized = false;

static bool wait_set(volatile uint32_t *reg, uint32_t mask, uint32_t value, uint32_t loops)
{
    while (loops > 0U) {
        if ((*reg & mask) == value) {
            return true;
        }
        loops--;
    }

    return false;
}

static void clock_use_hsi(void)
{
    RCC->CFGR0 = (RCC->CFGR0 & ~RCC_SW) | RCC_SW_HSI;
    (void)wait_set(&RCC->CFGR0, RCC_SWS, 0U, PLL_STARTUP_LOOP);
    SystemCoreClock = CORE_HSI_HZ;
}

static void clock_fallback(void)
{
    s_last_error = ERR_IO;
    clock_use_hsi();
    RCC->CTLR &= ~RCC_PLLON;
    s_sysclk_hz = CORE_HSI_HZ;
    s_pclk1_hz = CORE_HSI_HZ;
    s_pclk2_hz = CORE_HSI_HZ;
    s_initialized = true;
}

void pl_sys_init(void)
{
    bool is_hse_ready = false;

    if (s_initialized) {
        return;
    }

    RCC->CTLR |= RCC_HSEON;
    is_hse_ready = wait_set(&RCC->CTLR, RCC_HSERDY, RCC_HSERDY, HSE_STARTUP_LOOP);
    if (!is_hse_ready) {
        clock_fallback();
        return;
    }

    /* HCLK = SYSPLL/2，APB1/APB2 = HCLK；PLL = HSE×16 = 400MHz
       TODO(verify): 倍频/分频与 Flash SCKMOD 取自 EVT，需上板用 MCO 或串口误差复核 */
    RCC->CFGR0 &= ~(RCC_HPRE | RCC_PPRE1 | RCC_PPRE2 | RCC_PLLSRC | RCC_PLLMULL);
    RCC->CFGR0 |= RCC_HPRE_DIV2 | RCC_PPRE1_DIV1 | RCC_PPRE2_DIV1;
    RCC->CFGR0 |= RCC_PLLSRC_HSE | RCC_PLLMULL16;
    RCC->CTLR |= RCC_PLLON;

    if (!wait_set(&RCC->CTLR, RCC_PLLRDY, RCC_PLLRDY, PLL_STARTUP_LOOP)) {
        clock_fallback();
        return;
    }

    RCC->CFGR2 &= ~(RCC_SYSPLLSRC | RCC_SYSPLLDIV);
    RCC->CFGR2 |= RCC_SYSPLLSRC_PLL | RCC_SYSPLLDIV1;
    (void)wait_set(&RCC->CFGR2, RCC_SYSPLLSRC, RCC_SYSPLLSRC_PLL, PLL_STARTUP_LOOP);

    /* 200MHz 下 Flash 取指时钟取 SYSPLL/2，配置后立即上锁 */
    FLASH->KEYR = FLASH_KEY1;
    FLASH->KEYR = FLASH_KEY2;
    FLASH->MODEKEYR = FLASH_KEY1;
    FLASH->MODEKEYR = FLASH_KEY2;
    FLASH->CTLR = (FLASH->CTLR & ~FLASH_CTLR_SCKMOD) | FLASH_CTLR_SCKMOD_Div2;
    FLASH->CTLR |= FLASH_FAST_LOCK;

    RCC->CFGR2 |= RCC_SYSPLL_GATE;
    RCC->CFGR0 = (RCC->CFGR0 & ~RCC_SW) | RCC_SW_PLL;

    if (!wait_set(&RCC->CFGR0, RCC_SWS, RCC_SW_PLL, PLL_STARTUP_LOOP)) {
        clock_fallback();
        return;
    }

    s_sysclk_hz = CORE_SYSCLK_HZ;
    s_pclk1_hz = CORE_SYSCLK_HZ;
    s_pclk2_hz = CORE_SYSCLK_HZ;
    SystemCoreClock = CORE_SYSCLK_HZ;
    s_initialized = true;
}

uint32_t pl_sys_clk_hz(void)
{
    return s_sysclk_hz;
}

uint32_t pl_sys_pclk_hz(uint8_t bus)
{
    if (bus == 0U) {
        return s_pclk1_hz;
    }
    if (bus == 1U) {
        return s_pclk2_hz;
    }

    return 0U;
}

err_t pl_sys_last_error(void)
{
    return s_last_error;
}

pl_reset_cause_t pl_sys_reset_cause(void)
{
    pl_reset_cause_t cause = {0};
    uint32_t raw = RCC->RSTSCKR;

    cause.raw = raw;
    cause.por = (raw & RCC_PORRSTF) != 0U;
    cause.pin = (raw & RCC_PINRSTF) != 0U;
    cause.iwdg = (raw & RCC_IWDGRSTF) != 0U;
    cause.soft = (raw & RCC_SFTRSTF) != 0U;
    cause.lowpower = (raw & RCC_LPWRRSTF) != 0U;

    return cause;
}

void pl_sys_uid(uint8_t out[12])
{
    const volatile uint32_t *uid = (const volatile uint32_t *)UID_BASE;
    uint32_t i = 0U;
    uint32_t word = 0U;

    if (out == NULL) {
        return;
    }

    for (i = 0U; i < 3U; i++) {
        word = uid[i];
        out[4U * i] = (uint8_t)(word & 0xFFU);
        out[4U * i + 1U] = (uint8_t)((word >> 8) & 0xFFU);
        out[4U * i + 2U] = (uint8_t)((word >> 16) & 0xFFU);
        out[4U * i + 3U] = (uint8_t)((word >> 24) & 0xFFU);
    }
}

void pl_sys_reset(void)
{
    NVIC_SystemReset();
    for (;;) {
    }
}

void pl_sys_jump(uint32_t entry)
{
    (void)entry;
    /* TODO(next): 按 docs/05 §6.4 关中断、停 DMA/时基、pl_sys_deinit()、设 sp、
       fence.i 后 jr entry；骨架阶段只保留不返回的桩。 */
    for (;;) {
    }
}

void pl_sys_deinit(void)
{
    RCC->PB2PCENR &= ~(RCC_PB2Periph_GPIOA | RCC_PB2Periph_GPIOB | RCC_PB2Periph_GPIOC |
                       RCC_PB2Periph_GPIOD | RCC_PB2Periph_GPIOE | RCC_PB2Periph_USART1 |
                       RCC_PB2Periph_AFIO);
    RCC->PB1PCENR &= ~RCC_PB1Periph_TIM6;
    clock_use_hsi();
    RCC->CTLR &= ~RCC_PLLON;
    RCC->CTLR &= ~RCC_HSEON;

    s_sysclk_hz = CORE_HSI_HZ;
    s_pclk1_hz = CORE_HSI_HZ;
    s_pclk2_hz = CORE_HSI_HZ;
    s_initialized = false;
}

hw_pre_initcall(pl_sys_init);
