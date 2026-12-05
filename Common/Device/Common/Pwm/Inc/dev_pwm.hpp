/**
 * @file    dev_pwm.hpp
 * @brief   4 通道 PWM 设定输出（TIM2，docs/②架构契约/①架构与总规划.md §4.7）
 *
 * 契约：① 单通道周期/占空比设定，**互锁不在此层**（#9）；② 映射表 constexpr：
 * PWM1..4=CN5.10/12/14/16→CH2/CH3/CH5/CH6（扩展卡 08 §0.8，V2.39 恢复占用）；
 * ③ 上电停（无输出）。
 */

#pragma once

#include <cstdint>

#include "channel_bank.hpp"
#include "err_code.h"

namespace dev {

/** @brief 4 通道 PWM 设定输出（TIM2）。 */
class Pwm final : public ChannelBank<Pwm, 4U> {
public:
    static Pwm &instance();

    /** @brief hw_dev：TIM2 四通道 PWM 配置（上电停）。 */
    void init();

    /** @brief 单通道设定（1..4，duty ≤ period）；范围校验。 */
    err_t set(std::uint8_t ch, std::uint16_t duty, std::uint16_t period);

    /** @brief 单通道停止。 */
    err_t stop(std::uint8_t ch);

    /** @brief 通道→图形映射：PWM1..4→CH2/CH3/CH5/CH6（扩展卡 08 §0.8）。 */
    static constexpr std::uint8_t map(std::uint8_t ch);

private:
    Pwm() = default;
};

constexpr std::uint8_t Pwm::map(std::uint8_t ch)
{
    return (ch == 1U) ? 2U : ((ch == 2U) ? 3U : ((ch == 3U) ? 5U : 6U));
}

} // namespace dev
