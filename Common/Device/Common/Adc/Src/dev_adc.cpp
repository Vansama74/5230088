/**
 * @file    dev_adc.cpp
 * @brief   dev::Adc 实现：校准与工程量换算；契约见 dev_adc.hpp
 *
 * M9-b（2026-12-05）：docs/②架构契约/②接口契约.md §7.1 校准部分类化。
 */

#include "dev_adc.hpp"

#include "dev_param.hpp"
#include "hal_adc.hpp"
#include "initcall.h"

namespace dev {
namespace {

constexpr std::uint8_t k_ch_count = 4U;
constexpr std::uint16_t k_gain_default = 1000U; /* ×1000 定点 */

} // namespace

Adc &Adc::instance()
{
    static Adc inst;
    return inst;
}

void Adc::init()
{
    dev_param_t p = {};

    if (dev::Param::instance().load(p) == ERR_OK) {
        for (std::uint8_t ch = 0U; ch < k_ch_count; ch++) {
            zero_[ch] = p.adc_zero[ch];
            gain_[ch] = (p.adc_gain[ch] == 0U) ? k_gain_default : p.adc_gain[ch];
        }
    }
}

std::int32_t Adc::value_mv(std::uint8_t ch)
{
    if (ch >= k_ch_count) {
        return 0;
    }

    const std::uint32_t raw = hal::Adc::instance().read_raw(ch);
    const std::int32_t delta = static_cast<std::int32_t>(raw) - static_cast<std::int32_t>(zero_[ch]);

    return (delta * static_cast<std::int32_t>(gain_[ch])) / 1000;
}

err_t Adc::set_cal(std::uint8_t ch, std::uint16_t zero, std::uint16_t gain)
{
    if (ch >= k_ch_count) {
        return ERR_PARAM;
    }

    zero_[ch] = zero;
    gain_[ch] = (gain == 0U) ? k_gain_default : gain;

    /* 保存入 PARAM */
    dev_param_t p = {};
    if (dev::Param::instance().load(p) != ERR_OK) {
        return ERR_STATE;
    }
    p.adc_zero[ch] = zero;
    p.adc_gain[ch] = gain;

    return dev::Param::instance().save(p);
}

} // namespace dev

static void dev_adc_initcall(void)
{
    dev::Adc::instance().init();
}

hw_dev_initcall(dev_adc_initcall);
