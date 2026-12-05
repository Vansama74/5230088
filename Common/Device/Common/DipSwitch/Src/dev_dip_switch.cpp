/**
 * @file    dev_dip_switch.cpp
 * @brief   dev::DipSwitch 实现；契约见 dev_dip_switch.hpp
 *
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §4.2、docs/②架构契约/②接口契约.md §3.3
 */

#include "dev_dip_switch.hpp"

#include "board_pins.h"
#include "hal_gpio.hpp"
#include "initcall.h"

namespace dev {
namespace {

/* PE2..PE5 连续覆盖 SWITCH4..SWITCH1；段掩码由 BASE/COUNT 推导，改脚只改 board_pins.h */
constexpr std::uint16_t k_port_mask =
    static_cast<std::uint16_t>(((1UL << BOARD_DIP_COUNT) - 1UL) << BOARD_DIP_PIN_BASE);

void dip_initcall(void)
{
    DipSwitch::init_driver();
}

} // namespace

DipSwitch &DipSwitch::instance()
{
    static DipSwitch s_instance; /* 零初始化；无运行时构造副作用 */

    return s_instance;
}

void DipSwitch::init_driver()
{
    /* R45–R48 已外部 10k 上拉；内部上拉并联仅作兜底，不改变电平判读 */
    for (std::uint8_t i = 0U; i < BOARD_DIP_COUNT; i++) {
        (void)hal::gpio_detail::config(static_cast<std::uint8_t>(BOARD_DIP_PORT),
                                       static_cast<std::uint8_t>(BOARD_DIP_PIN_BASE + i),
                                       hal::GpioMode::InPull, hal::GpioPull::Up);
    }
}

std::uint8_t DipSwitch::mode() const
{
    const std::uint16_t port = hal::gpio_detail::read_port(static_cast<std::uint8_t>(BOARD_DIP_PORT));

    /* 开关 ON 端接 GND，取反后 ON=1；bit0..3 与 mode 位序一致，无需重排 */
    return static_cast<std::uint8_t>((~port & k_port_mask) >> BOARD_DIP_PIN_BASE);
}

hw_dev_initcall(dip_initcall);

} // namespace dev
