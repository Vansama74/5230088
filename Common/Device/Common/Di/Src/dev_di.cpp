/**
 * @file    dev_di.cpp
 * @brief   dev::Di 实现：12 路数字输入去抖；契约见 dev_di.hpp
 *
 * M9-b（2026-12-05）：docs/②架构契约/②接口契约.md §8.1 纸面契约类化。
 * 去抖：10ms 节拍 × 连续 N 次一致（N 由 PARAM di_debounce_ms 换算，10..20ms
 * → 2 次）；低有效（DI_ACTIVE_LOW=1）。引脚映射见 board_pins.h。
 */

#include "dev_di.hpp"

#include "board_config.h"
#include "board_pins.h"
#include "dev_param.hpp"
#include "hal_gpio.hpp"
#include "initcall.h"

namespace dev {
namespace {

constexpr std::uint16_t k_mask12 = 0x0FFFU;
constexpr std::uint8_t k_ch_count = 12U;

} // namespace

Di &Di::instance()
{
    static Di inst;
    return inst;
}

void Di::init()
{
    for (std::uint8_t ch = 1U; ch <= k_ch_count; ch++) {
        const std::uint8_t port = static_cast<std::uint8_t>(BOARD_DI_PORT(ch));
        const std::uint8_t pin = static_cast<std::uint8_t>(BOARD_DI_PIN(ch));

        (void)hal::gpio_detail::config(port, pin, hal::GpioMode::InPull, hal::GpioPull::Up);
    }
}

void Di::poll()
{
    std::uint16_t raw = 0U;

    for (std::uint8_t ch = 0U; ch < k_ch_count; ch++) {
        const std::uint8_t port = static_cast<std::uint8_t>(BOARD_DI_PORT(static_cast<std::uint8_t>(ch + 1U)));
        const std::uint8_t pin = static_cast<std::uint8_t>(BOARD_DI_PIN(static_cast<std::uint8_t>(ch + 1U)));
        const bool level = hal::gpio_detail::read(port, pin);

        if (level == (DI_ACTIVE_LOW == 0U)) { /* 有效判定（低有效时低电平=1） */
            raw |= static_cast<std::uint16_t>(1U << ch);
        }
    }

    /* 去抖：与上一拍不一致 → 进入 pending，连续 2 拍一致才落 stable */
    if (raw != pending_) {
        pending_ = raw;
        pending_start_ticks_ = 0U;
        return;
    }

    pending_start_ticks_++;
    if (pending_start_ticks_ >= 2U) { /* 10ms 节拍 × 2 = 20ms 窗口上限 */
        if (pending_ != state_bits_) {
            changed_ = static_cast<std::uint16_t>((state_bits_ ^ pending_) & k_mask12);
            state_bits_ = pending_;
        }
        pending_start_ticks_ = 2U;
    }
}

std::uint16_t Di::state() const
{
    return state_bits_;
}

std::uint16_t Di::changed()
{
    const std::uint16_t c = changed_;

    changed_ = 0U;
    return c;
}

bool Di::get(std::uint8_t ch) const
{
    if (ch >= k_ch_count) {
        return false;
    }
    return (state_bits_ & static_cast<std::uint16_t>(1U << ch)) != 0U;
}

} // namespace dev

static void dev_di_initcall(void)
{
    dev::Di::instance().init();
}

hw_dev_initcall(dev_di_initcall);
