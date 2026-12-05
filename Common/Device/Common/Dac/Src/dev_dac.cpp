/**
 * @file    dev_dac.cpp
 * @brief   dev::Dac 实现：2 通道 DAC 设定输出；契约见 dev_dac.hpp
 *
 * M9-b（2026-12-05）：docs/②架构契约/②接口契约.md §7.2 纸面契约类化。
 * DAC1=PA4（CN5.15）、DAC2=PA5（CN5.13）；12bit 右对齐。互锁在业务层（#9）。
 * 寄存器细节待板上验证校对。
 */

#include "dev_dac.hpp"

#include "board_pins.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_gpio.hpp"
#include "initcall.h"

namespace dev {

Dac &Dac::instance()
{
    static Dac inst;
    return inst;
}

void Dac::init()
{
    RCC->PB1PCENR |= RCC_PB1Periph_DAC;

    /* PA4/PA5 模拟输出 */
    hal::gpio_detail::config(BOARD_PORT_A, 4U, hal::GpioMode::Analog, hal::GpioPull::None);
    hal::gpio_detail::config(BOARD_PORT_A, 5U, hal::GpioMode::Analog, hal::GpioPull::None);

    DAC->CTLR |= DAC_EN1 | DAC_EN2;
    DAC->R12BDHR1 = 0U;
    DAC->R12BDHR2 = 0U;
}

err_t Dac::set(std::uint8_t ch, std::uint16_t value)
{
    if ((ch == 0U) || (ch > 2U) || (value > 0x0FFFU)) {
        return ERR_PARAM;
    }

    value_[ch - 1U] = value;
    if (ch == 1U) {
        DAC->R12BDHR1 = value;
    }
    else {
        DAC->R12BDHR2 = value;
    }

    return ERR_OK;
}

std::uint16_t Dac::get(std::uint8_t ch) const
{
    if ((ch == 0U) || (ch > 2U)) {
        return 0U;
    }
    return value_[ch - 1U];
}

} // namespace dev

static void dev_dac_initcall(void)
{
    dev::Dac::instance().init();
}

hw_dev_initcall(dev_dac_initcall);
