/**
 * @file    dev_do.hpp
 * @brief   12 路数字输出：set/掩码 + 安全态（docs/②架构契约/①架构与总规划.md §4.5）
 *
 * 契约：① init 读 PARAM do_safe_mask 并输出安全态电平（默认 0=全灭——复位/故障
 * 时不得乱输出，#18）；② 运行期 set 不限制（运行期安全由业务层负责，同 #9 互锁）；
 * ③ 10k 下拉端接，复位期间高阻保持低（docs/①硬件/①主控板硬件详情.md §7.3）。
 * 详见 docs/②架构契约/②接口契约.md §8.2
 */

#pragma once

#include <cstdint>

#include "channel_bank.hpp"
#include "err_code.h"

namespace dev {

/** @brief 12 路数字输出（高有效）。 */
class Do final : public ChannelBank<Do, 12U> {
public:
    static Do &instance();

    /** @brief hw_dev：读 PARAM do_safe_mask 并输出安全态电平。 */
    void init();

    /** @brief 单通道设定；范围校验。 */
    err_t set(std::uint8_t ch, bool on);

    /** @brief 整组设定；范围校验（位图 12 位）。 */
    err_t set_mask(std::uint16_t mask);

    /** @brief 当前输出位图。 */
    std::uint16_t state() const;

private:
    Do() = default;
};

} // namespace dev
