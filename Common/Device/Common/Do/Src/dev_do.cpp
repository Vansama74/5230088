/**
 * @file    dev_do.cpp
 * @brief   dev::Do 实现：12 路数字输出；契约见 dev_do.hpp
 *
 * M9-b（2026-12-05）：docs/②架构契约/②接口契约.md §8.2 纸面契约类化。
 * safe_mask 语义（#18）：复位/故障时输出该位图（PARAM do_safe_mask，默认 0=全灭）；
 * 运行期 set 不限制，运行期安全由业务层负责（与互锁同层）。
 */

#include "dev_do.hpp"

#include "board_config.h"
#include "board_pins.h"
#include "dev_param.hpp"
#include "hal_gpio.hpp"
#include "initcall.h"

namespace dev {
namespace {

constexpr std::uint8_t k_ch_count = 12U;

} // namespace

Do &Do::instance()
{
    static Do inst;
    return inst;
}

void Do::init()
{
    for (std::uint8_t ch = 1U; ch <= k_ch_count; ch++) {
        const std::uint8_t port = static_cast<std::uint8_t>(BOARD_DO_PORT(ch));
        const std::uint8_t pin = static_cast<std::uint8_t>(BOARD_DO_PIN(ch));

        hal::gpio_detail::write(port, pin, false); /* 先电平后方向（防毛刺） */
        (void)hal::gpio_detail::config(port, pin, hal::GpioMode::OutPP, hal::GpioPull::Down);
    }

    /* 读 PARAM do_safe_mask 并输出安全态电平（默认 0 = 全灭） */
    dev_param_t p = {};
    if (dev::Param::instance().load(p) != ERR_OK) {
        p.do_safe_mask = 0U;
    }
    (void)set_mask(p.do_safe_mask);
}

err_t Do::set(std::uint8_t ch, bool on)
{
    if (ch >= k_ch_count) {
        return ERR_PARAM;
    }

    const std::uint8_t port = static_cast<std::uint8_t>(BOARD_DO_PORT(static_cast<std::uint8_t>(ch + 1U)));
    const std::uint8_t pin = static_cast<std::uint8_t>(BOARD_DO_PIN(static_cast<std::uint8_t>(ch + 1U)));

    hal::gpio_detail::write(port, pin, on);
    if (on) {
        state_bits_ |= static_cast<std::uint16_t>(1U << ch);
    }
    else {
        state_bits_ &= static_cast<std::uint16_t>(~(1U << ch));
    }

    return ERR_OK;
}

err_t Do::set_mask(std::uint16_t mask)
{
    mask &= 0x0FFFU; /* 12 位 */

    for (std::uint8_t ch = 0U; ch < k_ch_count; ch++) {
        const std::uint8_t port = static_cast<std::uint8_t>(BOARD_DO_PORT(static_cast<std::uint8_t>(ch + 1U)));
        const std::uint8_t pin = static_cast<std::uint8_t>(BOARD_DO_PIN(static_cast<std::uint8_t>(ch + 1U)));

        hal::gpio_detail::write(port, pin, (mask & static_cast<std::uint16_t>(1U << ch)) != 0U);
    }
    state_bits_ = mask;

    return ERR_OK;
}

std::uint16_t Do::state() const
{
    return state_bits_;
}

} // namespace dev

static void dev_do_initcall(void)
{
    dev::Do::instance().init();
}

hw_dev_initcall(dev_do_initcall);
