/**
 * @file    dev_dac.hpp
 * @brief   2 通道设定输出 DAC1/DAC2（docs/②架构契约/①架构与总规划.md §4.7）
 *
 * 契约：① 单通道设定 + 范围校验，**互锁不在此层**（#9，业务层负责）；② 映射表
 * constexpr：DAC1=CN5.15/PA4→CH1、DAC2=CN5.13/PA5→CH4（扩展卡 08 §0.8）。
 */

#pragma once

#include <cstdint>

#include "channel_bank.hpp"
#include "err_code.h"

namespace dev {

/** @brief 2 通道 DAC 设定输出。 */
class Dac final : public ChannelBank<Dac, 2U> {
public:
    static Dac &instance();

    /** @brief hw_dev：DAC1/DAC2 输出配置（上电输出 0）。 */
    void init();

    /** @brief 单通道设定（1..2）；范围校验。 */
    err_t set(std::uint8_t ch, std::uint16_t value);

    /** @brief 当前设定值。 */
    std::uint16_t get(std::uint8_t ch) const;

    /** @brief 通道→图形映射：DAC1→CH1、DAC2→CH4（扩展卡 08 §0.8）。 */
    static constexpr std::uint8_t map(std::uint8_t ch);

private:
    Dac() = default;

    std::uint16_t value_[2] = {0U, 0U};
};

constexpr std::uint8_t Dac::map(std::uint8_t ch)
{
    return (ch == 1U) ? 1U : 4U;
}

} // namespace dev
