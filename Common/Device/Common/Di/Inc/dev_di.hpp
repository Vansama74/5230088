/**
 * @file    dev_di.hpp
 * @brief   12 路数字输入：去抖/状态/边沿（docs/②架构契约/①架构与总规划.md §4.4）
 *
 * 契约：① CN1 低有效（DI_ACTIVE_LOW）；② poll 由 dev::InputMonitor 10ms 节拍
 * 驱动，去抖窗口取 PARAM di_debounce_ms（10..20ms 校验）；③ changed 读后清。
 * 详见 docs/②架构契约/②接口契约.md §8.1
 */

#pragma once

#include <cstdint>

#include "channel_bank.hpp"

namespace dev {

/** @brief 12 路数字输入（低有效）。 */
class Di final : public ChannelBank<Di, 12U> {
public:
    static Di &instance();

    /** @brief hw_dev：12 路输入配置（DI_ACTIVE_LOW）。 */
    void init();

    /** @brief 去抖状态机推进（InputMonitor 10ms 节拍）。 */
    void poll();

    /** @brief 当前稳定电平位图（1=有效）。 */
    std::uint16_t state() const;

    /** @brief 自上次读取以来的变化位图（读后清）。 */
    std::uint16_t changed();

    /** @brief 单通道稳定电平（0..11）。 */
    bool get(std::uint8_t ch) const;

private:
    Di() = default;

    std::uint16_t stable_ = 0U;
    std::uint16_t pending_ = 0U;
    std::uint16_t changed_ = 0U;
    std::uint32_t debounce_ticks_ = 0U;
    std::uint32_t last_poll_ms_ = 0U;
    std::uint16_t pending_start_ticks_ = 0U;
};

} // namespace dev
