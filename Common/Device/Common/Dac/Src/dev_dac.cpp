/**
 * @file    dev_dac.cpp
 * @brief   dev::Dac 实现：2 通道 DAC 设定输出（通道策略）；契约见 dev_dac.hpp
 *
 * 芯片访问已上收 hal::Dac（契约册 §2.17）——本层只做
 * 范围校验、影子值与映射。DAC1=PA4（CN5.15）、DAC2=PA5（CN5.13）；12bit
 * 右对齐。互锁在业务层（#9）。
 */

#include "dev_dac.hpp"

#include "hal_dac.hpp"
#include "initcall.h"

namespace dev
{

Dac &Dac::instance()
{
    static Dac inst;
    return inst;
}

void Dac::init()
{
    hal::Dac::init();
}

err_t Dac::set(std::uint8_t ch, std::uint16_t value)
{
    if ((ch == 0U) || (ch > 2U) || (value > 0x0FFFU))
    {
        return ERR_PARAM;
    }

    value_[ch - 1U] = value;
    hal::Dac::set(ch, value);

    return ERR_OK;
}

std::uint16_t Dac::get(std::uint8_t ch) const
{
    if ((ch == 0U) || (ch > 2U))
    {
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
