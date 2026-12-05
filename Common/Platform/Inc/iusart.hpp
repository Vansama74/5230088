/**
 * @file    iusart.hpp
 * @brief   串口抽象接口（ChipBackend 形态，docs/②架构契约/①架构与总规划.md §4.15.1）
 *
 * 裁决 #25：每外设抽象接口 + 芯片 impl（工厂按构建目标选择，编译期）。接口
 * 单实现也成立（compile firewall + 换芯片 seam）。首件落地 IUsart；其余外设
 * 接口随 M9-b 后续批次补齐。
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal {

/** @brief 串口抽象接口（只列契约方法，芯片类型不进接口）。 */
struct IUsart {
    virtual ~IUsart() = default;

    virtual err_t write(const void *buf, std::uint32_t len) = 0;
    virtual std::int32_t read(void *buf, std::uint32_t len) = 0;
    virtual std::uint32_t tx_free() const = 0;
    virtual std::uint32_t rx_available() const = 0;
};

/** @brief 工厂：n=1,3,7,8 → ch32v4x impl 静态实例。 */
IUsart &usart(std::uint8_t n);

} // namespace hal
