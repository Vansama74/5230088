/**
 * @file    hal_pwm.cpp
 * @brief   hal::Pwm 实现：TIM2 寄存器与引脚配置；契约见 hal_pwm.hpp
 *
 * 限制见 hal_pwm.hpp 文件头；本文件实现限制 ①②③。
 * 详见 docs/②架构契约/②接口契约.md §2.18
 */

#include "hal_pwm.hpp"

#include "board_pins.h"
#include "hal_gpio.hpp"
#include "initcall.h"

/* ---- chip access ---- */
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"

namespace hal
{

void Pwm::init()
{
    /* ---- chip access ---- */
    RCC->PB1PCENR |= RCC_PB1Periph_TIM2;

    /* PA0..PA3 复用输出（TIM2_CH1..CH4） */
    hal::gpio_detail::config(BOARD_PORT_A, 0U, hal::GpioMode::AfPP, hal::GpioPull::None);
    hal::gpio_detail::config(BOARD_PORT_A, 1U, hal::GpioMode::AfPP, hal::GpioPull::None);
    hal::gpio_detail::config(BOARD_PORT_A, 2U, hal::GpioMode::AfPP, hal::GpioPull::None);
    hal::gpio_detail::config(BOARD_PORT_A, 3U, hal::GpioMode::AfPP, hal::GpioPull::None);

    /* 上电停：输出 0 */
    TIM2->CCER = 0U;
    TIM2->CH1CVR = 0U;
    TIM2->CH2CVR = 0U;
    TIM2->CH3CVR = 0U;
    TIM2->CH4CVR = 0U;
}

void Pwm::set(std::uint8_t ch, std::uint16_t duty, std::uint16_t period)
{
    /* ---- chip access ---- */
    if (period != TIM2->ATRLR)
    {
        TIM2->ATRLR = period;
    }
    TIM2->CCER |= static_cast<std::uint16_t>(1U << ((ch - 1U) * 4U)); /* CCxE */

    switch (ch)
    {
    case 1U:
        TIM2->CH1CVR = duty;
        break;
    case 2U:
        TIM2->CH2CVR = duty;
        break;
    case 3U:
        TIM2->CH3CVR = duty;
        break;
    default:
        TIM2->CH4CVR = duty;
        break;
    }

    TIM2->CTLR1 |= TIM_CEN;
}

void Pwm::stop(std::uint8_t ch)
{
    /* ---- chip access ---- */
    TIM2->CCER &= static_cast<std::uint16_t>(~(1U << ((ch - 1U) * 4U)));
}

} // namespace hal

static void hal_pwm_initcall(void)
{
    hal::Pwm::init();
}

hw_pl_initcall(hal_pwm_initcall);
