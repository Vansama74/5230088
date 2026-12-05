/**
 * @file    hal_rtc.cpp
 * @brief   RTC 备份域寄存器读写实现；契约见 hal_rtc.hpp
 *
 * 寄存器映射（docs/②架构契约/②接口契约.md §1.7）：BKP 外设 16 位 DATAR1..42，本设计占用
 * DATAR1..6，32 位寄存器 = 相邻两个 16 位（低字在前）。
 * 写入前需 PWR_CTLR.DBP 解开备份域写保护 + BKP 时钟（PB1PCENR）。
 */

#include "hal_rtc.hpp"

#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "initcall.h"

namespace
{

/* ---- chip access ---- */
volatile std::uint16_t *bkp_reg(std::uint8_t idx, std::uint8_t half)
{
    /* DATAR1..6 与 DR0..DR2 连续映射：低 16 位 = 偶数编号，高 16 位 = 奇数编号 */
    const std::uint8_t base = static_cast<std::uint8_t>(idx * 2U + 1U + half);

    return reinterpret_cast<volatile std::uint16_t *>(reinterpret_cast<std::uintptr_t>(&BKP->DATAR1) +
                                                      (base - 1U) * 4U);
}

} // namespace

void hal::Rtc::init()
{
    RCC->PB1PCENR |= (RCC_PB1Periph_PWR | RCC_PB1Periph_BKP);
    PWR->CTLR |= PWR_CTLR_DBP;
}

bool hal::Rtc::ready()
{
    return ((RCC->PB1PCENR & RCC_PB1Periph_BKP) != 0U) && ((PWR->CTLR & PWR_CTLR_DBP) != 0U);
}

err_t hal::Rtc::write(std::uint8_t idx, std::uint32_t val)
{
    if (idx >= kRegCount)
    {
        return ERR_PARAM;
    }
    if (!ready())
    {
        return ERR_STATE;
    }

    *bkp_reg(idx, 0U) = static_cast<std::uint16_t>(val & 0xFFFFU);
    *bkp_reg(idx, 1U) = static_cast<std::uint16_t>((val >> 16) & 0xFFFFU);

    return ERR_OK;
}

err_t hal::Rtc::read(std::uint8_t idx, std::uint32_t &val)
{
    if (idx >= kRegCount)
    {
        return ERR_PARAM;
    }
    if (!ready())
    {
        return ERR_STATE;
    }

    val = static_cast<std::uint32_t>(*bkp_reg(idx, 0U)) | (static_cast<std::uint32_t>(*bkp_reg(idx, 1U)) << 16);

    return ERR_OK;
}

/* 类静态成员不能直接进 initcall 宏（:: 无法拼接符号名）：用文件级垫片转发 */
static void hal_rtc_initcall(void)
{
    hal::Rtc::init();
}

hw_pl_initcall(hal_rtc_initcall);
