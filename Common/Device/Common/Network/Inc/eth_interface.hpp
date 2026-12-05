/**
 * @file    eth_interface.hpp
 * @brief   以太网抽象接口（ChipBackend 形态，docs/②架构契约/①架构与总规划.md §4.15.5 ⑦）
 *
 * 裁决 #25/#29：dev::Eth 抽象接口 + PHY impl（PHY 芯片可换）。工厂返回
 * ch32v4x 内置 PHY 实现（转发 dev::Eth）。
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace dev {

/** @brief 以太网抽象接口（只列契约方法，芯片类型不进接口）。 */
struct IEth {
    virtual ~IEth() = default;

    virtual err_t start() = 0;
    virtual err_t stop() = 0;
    virtual err_t get_mac(std::uint8_t mac[6]) = 0;
    virtual bool link_up() const = 0;
    virtual void poll_link() = 0;
};

/** @brief 工厂：ch32v4x 内置 PHY 实现静态实例。 */
IEth &eth();

} // namespace dev
