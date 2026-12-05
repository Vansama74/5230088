/**
 * @file    dev_pwm.cpp
 * @brief   dev::Pwm 实现：TIM2 四通道 PWM；契约见 dev_pwm.hpp
 *
 * M9-b（2026-12-05）：docs/②架构契约/②接口契约.md §7.3 纸面契约类化。
 * PWM1..4 = PA0..PA3（CN5.10/12/14/16，V2.39 恢复占用）。互锁在业务层（#9）。
 * 寄存器细节待板上验证校对。
 */

#include "dev_pwm.hpp"

#include "board_pins.h"
#include "ch32v4x7.h"
#include "ch32v4x7_rcc.h"
#include "hal_gpio.hpp"
#include "initcall.h"

namespace dev {

Pwm &Pwm::instance()
{
    static Pwm inst;
    return inst;
}

void Pwm::init()
{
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

err_t Pwm::set(std::uint8_t ch, std::uint16_t duty, std::uint16_t period)
{
    if ((ch == 0U) || (ch > 4U) || (duty > period) || (period == 0U)) {
        return ERR_PARAM;
    }

    if (period != TIM2->ATRLR) {
        TIM2->ATRLR = period;
    }
    TIM2->CCER |= static_cast<std::uint16_t>(1U << ((ch - 1U) * 4U)); /* CCxE */

    switch (ch) {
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

    return ERR_OK;
}

err_t Pwm::stop(std::uint8_t ch)
{
    if ((ch == 0U) || (ch > 4U)) {
        return ERR_PARAM;
    }

    TIM2->CCER &= static_cast<std::uint16_t>(~(1U << ((ch - 1U) * 4U)));

    return ERR_OK;
}

} // namespace dev

static void dev_pwm_initcall(void)
{
    dev::Pwm::instance().init();
}

hw_dev_initcall(dev_pwm_initcall);
