/**
 * @file    hal_dac.cpp
 * @brief   hal::Dac 实现：DAC 寄存器与模拟脚配置；契约见 hal_dac.hpp
 *
 * 限制见 hal_dac.hpp 文件头；本文件实现限制 ①②③。
 * 详见 docs/②架构契约/②接口契约.md §2.17
 */

#include "hal_dac.hpp"

#include "board_pins.h"
#include "hal_gpio.hpp"
#include "initcall.h"

/* ---- chip access ---- */
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"

namespace hal
{

void Dac::init()
{
    /* ---- chip access ---- */
    RCC->PB1PCENR |= RCC_PB1Periph_DAC;

    /* PA4/PA5 模拟输出 */
    hal::gpio_detail::config(BOARD_PORT_A, 4U, hal::GpioMode::Analog, hal::GpioPull::None);
    hal::gpio_detail::config(BOARD_PORT_A, 5U, hal::GpioMode::Analog, hal::GpioPull::None);

    /* ---- chip access ---- */
    DAC->CTLR |= DAC_EN1 | DAC_EN2;
    DAC->R12BDHR1 = 0U;
    DAC->R12BDHR2 = 0U;
}

void Dac::set(std::uint8_t ch, std::uint16_t value)
{
    /* ---- chip access ---- */
    if (ch == 1U)
    {
        DAC->R12BDHR1 = value;
    }
    else
    {
        DAC->R12BDHR2 = value;
    }
}

} // namespace hal

static void hal_dac_initcall(void)
{
    hal::Dac::init();
}

hw_pl_initcall(hal_dac_initcall);
