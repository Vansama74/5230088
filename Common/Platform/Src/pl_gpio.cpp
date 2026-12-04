/**
 * @file    pl_gpio.cpp
 * @brief   C 兼容垫片：全部转发到 hal::Gpio 的唯一实现；迁移完成后删除
 *
 * 本文件只保留 C 链接 API（pl_gpio.h），供尚未迁移的 pl_uart/pl_eth 等使用。
 * 新代码一律使用 hal::Gpio<Port, Pin>（docs/②架构契约/②接口契约.md（附录卷 II） §3.2）。
 */

#include "pl_gpio.h"

#include "hal_gpio.hpp"
#include "initcall.h"

namespace {

hal::GpioMode to_mode(pl_gpio_mode_t mode)
{
    return static_cast<hal::GpioMode>(static_cast<std::uint8_t>(mode));
}

hal::GpioPull to_pull(pl_gpio_pull_t pull)
{
    return static_cast<hal::GpioPull>(static_cast<std::uint8_t>(pull));
}

} // namespace

void pl_gpio_init(void)
{
    hal::gpio_detail::init_ports();
}

err_t pl_gpio_config(pl_port_t port, uint8_t pin, pl_gpio_mode_t mode, pl_gpio_pull_t pull)
{
    return hal::gpio_detail::config(static_cast<std::uint8_t>(port), pin, to_mode(mode),
                                    to_pull(pull));
}

err_t pl_gpio_config_af(pl_port_t port, uint8_t pin, uint8_t af)
{
    (void)af; /* CH32V4x7 的复用编号由引脚固定，参数仅登记 */

    return hal::gpio_detail::config(static_cast<std::uint8_t>(port), pin,
                                    hal::GpioMode::AfPP, hal::GpioPull::None);
}

void pl_gpio_write(pl_port_t port, uint8_t pin, bool high)
{
    hal::gpio_detail::write(static_cast<std::uint8_t>(port), pin, high);
}

bool pl_gpio_read(pl_port_t port, uint8_t pin)
{
    return hal::gpio_detail::read(static_cast<std::uint8_t>(port), pin);
}

void pl_gpio_write_mask(pl_port_t port, uint16_t value, uint16_t mask)
{
    hal::gpio_detail::write_mask(static_cast<std::uint8_t>(port), value, mask);
}

uint16_t pl_gpio_read_port(pl_port_t port)
{
    return hal::gpio_detail::read_port(static_cast<std::uint8_t>(port));
}

void pl_gpio_toggle(pl_port_t port, uint8_t pin)
{
    hal::gpio_detail::toggle(static_cast<std::uint8_t>(port), pin);
}

hw_pre_initcall(pl_gpio_init);
