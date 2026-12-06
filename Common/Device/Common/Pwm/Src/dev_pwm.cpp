/**
 * @file    dev_pwm.cpp
 * @brief   dev::Pwm 实现：TIM2 四通道 PWM（通道策略）；契约见 dev_pwm.hpp
 *
 * 芯片访问已上收 hal::Pwm（契约册 §2.18）——本层只做范围校验
 * 与映射。PWM1..4 = PA0..PA3（CN5.10/12/14/16，V2.39 恢复占用）。互锁在
 * 业务层（#9）。
 */

#include "dev_pwm.hpp"

#include "hal_pwm.hpp"
#include "initcall.h"

namespace dev
{

Pwm &Pwm::instance()
{
    static Pwm inst;
    return inst;
}

void Pwm::init()
{
    hal::Pwm::init();
}

err_t Pwm::set(std::uint8_t ch, std::uint16_t duty, std::uint16_t period)
{
    if ((ch == 0U) || (ch > 4U) || (duty > period) || (period == 0U))
    {
        return ERR_PARAM;
    }

    hal::Pwm::set(ch, duty, period);

    return ERR_OK;
}

err_t Pwm::stop(std::uint8_t ch)
{
    if ((ch == 0U) || (ch > 4U))
    {
        return ERR_PARAM;
    }

    hal::Pwm::stop(ch);

    return ERR_OK;
}

} // namespace dev

static void dev_pwm_initcall(void)
{
    dev::Pwm::instance().init();
}

hw_dev_initcall(dev_pwm_initcall);
