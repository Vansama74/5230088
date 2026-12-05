/**
 * @file    dev_adc.hpp
 * @brief   ADC 校准与工程量换算（docs/②架构契约/①架构与总规划.md §4.6）
 *
 * 契约：① zero/gain 经 PARAM 既有字段（adc_zero[4]/adc_gain[4]，×1000 定点），
 * 无效时默认 zero=0、gain=1000；② value_mv = (raw - zero) * gain / 1000。
 */

#pragma once

#include <cstdint>

#include "channel_bank.hpp"
#include "err_code.h"

namespace dev {

/** @brief ADC 校准与工程量换算（raw → mV）。 */
class Adc final : public ChannelBank<Adc, 4U> {
public:
    static Adc &instance();

    /** @brief hw_dev：加载 PARAM adc_zero/gain。 */
    void init();

    /** @brief 工程量换算：raw → mV（×1000 定点）。 */
    std::int32_t value_mv(std::uint8_t ch);

    /** @brief 校准并保存入 PARAM（对应 docs/②架构契约/②接口契约.md §7.1 dev_adc_set_cal；
     *  流程由未来业务协议触发）。 */
    err_t set_cal(std::uint8_t ch, std::uint16_t zero, std::uint16_t gain);

private:
    Adc() = default;

    std::uint16_t zero_[4] = {0U, 0U, 0U, 0U};
    std::uint16_t gain_[4] = {1000U, 1000U, 1000U, 1000U};
};

} // namespace dev
