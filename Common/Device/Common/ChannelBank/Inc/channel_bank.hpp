/**
 * @file    channel_bank.hpp
 * @brief   多通道设备骨架（CRTP mixin，docs/②架构契约/①架构与总规划.md §4.14.1）
 *
 * 只抽「通道索引 → 范围校验 → 状态位图」骨架，不抽通道语义（值类型/时序/校准
 * 各自保留）；编译期零开销（无 vtable）。映射表由派生类以 constexpr 数组提供，
 * 基类提供 map() 转发与越界钳制。
 */

#pragma once

#include <cstdint>

namespace dev {

/** @brief 多通道设备骨架：Derived 提供 k_ch_count 与 map()。 */
template <typename Derived, std::uint8_t N>
class ChannelBank {
protected:
    ChannelBank() = default;

    /** @brief 通道号范围校验（0..N-1）。 */
    static bool index_ok(std::uint8_t ch)
    {
        return ch < N;
    }

    /** @brief 通道号钳制（越界归末通道，防御式）。 */
    static std::uint8_t clamp(std::uint8_t ch)
    {
        return index_ok(ch) ? ch : static_cast<std::uint8_t>(N - 1U);
    }

    /** @brief 稳定状态位图（N ≤ 16 时单字）。 */
    std::uint16_t state_bits_ = 0U;
};

} // namespace dev
