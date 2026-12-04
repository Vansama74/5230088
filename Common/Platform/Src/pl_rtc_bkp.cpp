/**
 * @file    pl_rtc_bkp.cpp
 * @brief   RTC 备份域寄存器读写实现；契约见 pl_rtc_bkp.h
 *
 * 寄存器映射（docs/②架构契约/②接口契约.md §1.7）：BKP 外设 16 位 DATAR1..42，本设计占用
 * DATAR1..6，32 位寄存器 = 相邻两个 16 位（低字在前）。
 * 写入前需 PWR_CTLR.DBP 解开备份域写保护 + BKP 时钟（PB1PCENR）。
 */

#include "pl_rtc_bkp.h"

#include <stddef.h>

#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "initcall.h"

static volatile uint16_t *bkp_reg(uint8_t idx, uint8_t half)
{
    /* DATAR1..6 与 DR0..DR2 连续映射：低 16 位 = 偶数编号，高 16 位 = 奇数编号 */
    const uint8_t base = (uint8_t)(idx * 2U + 1U + half);

    return (volatile uint16_t *)((uintptr_t)&BKP->DATAR1 + (uintptr_t)((base - 1U) * 4U));
}

void pl_rtc_bkp_init(void)
{
    /* 时钟使能（PWR 与 BKP 同在 PB1 总线）；DBP 解开备份域写保护 */
    RCC->PB1PCENR |= (RCC_PB1Periph_PWR | RCC_PB1Periph_BKP);
    PWR->CTLR |= PWR_CTLR_DBP;
}

bool pl_rtc_bkp_ready(void)
{
    return ((RCC->PB1PCENR & RCC_PB1Periph_BKP) != 0U) &&
           ((PWR->CTLR & PWR_CTLR_DBP) != 0U);
}

err_t pl_rtc_bkp_write(uint8_t idx, uint32_t val)
{
    if (idx >= PL_RTC_BKP_REG_COUNT) {
        return ERR_PARAM;
    }
    if (!pl_rtc_bkp_ready()) {
        return ERR_STATE;
    }

    *bkp_reg(idx, 0U) = (uint16_t)(val & 0xFFFFU);
    *bkp_reg(idx, 1U) = (uint16_t)((val >> 16) & 0xFFFFU);

    return ERR_OK;
}

err_t pl_rtc_bkp_read(uint8_t idx, uint32_t *val)
{
    if ((val == NULL) || (idx >= PL_RTC_BKP_REG_COUNT)) {
        return ERR_PARAM;
    }
    if (!pl_rtc_bkp_ready()) {
        return ERR_STATE;
    }

    *val = (uint32_t)(*bkp_reg(idx, 0U)) | ((uint32_t)(*bkp_reg(idx, 1U)) << 16);

    return ERR_OK;
}

hw_pl_initcall(pl_rtc_bkp_init);
