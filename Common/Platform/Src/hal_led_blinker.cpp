/**
 * @file    hal_led_blinker.cpp
 * @brief   hal::LedBlinker 实现：单灯模式引擎；契约见 hal_led_blinker.hpp
 *
 * M9-a（2026-12-05）：dev::Led 上收 hal 层（docs/②架构契约/①架构与总规划.md 裁决 #11）。
 * Breath 渲染沿用原 dev_led 语义（3s：渐亮 1s + 渐暗 1s + 灭 1s；PWM 10ms/10 级、
 * 低于 30% 占空比视为灭——2026-12-04 板上实测低占空比短脉冲有闪烁感）。
 * 详见 docs/②架构契约/①架构与总规划.md §4.3
 */

#include "hal_led_blinker.hpp"

#include "hal_gpio.hpp"
#include "hal_tick.hpp"

namespace hal {
namespace {

constexpr std::uint32_t k_breath_period_ms = 3000U; /**< 3s 呼吸周期 */
constexpr std::uint32_t k_breath_pwm_ms = 10U;      /**< PWM 子周期 10ms（100Hz） */
constexpr std::uint32_t k_breath_levels = 10U;      /**< 10 级亮度 */
constexpr std::uint32_t k_breath_min_level = 3U;    /**< <30% 占空比视为灭 */
constexpr std::uint32_t k_breath_ramp_ms = 1000U;   /**< 渐亮/渐暗各 1s */

} // namespace

std::uint32_t LedBlinker::toggle_interval_ms(Mode mode)
{
    switch (mode) {
        case Mode::Blink500ms:
            return 250U; /* 周期 500ms，亮灭各半 */
        case Mode::Blink2s:
            return 1000U;
        case Mode::Heartbeat1s:
            return 500U; /* 周期 1s */
        default:
            return 0U;
    }
}

void LedBlinker::init(std::uint8_t port, std::uint8_t pin, Mode initial)
{
    /* 契约①：先写目标电平再切输出模式，避免毛刺；幂等 */
    hal::gpio_detail::write(port, pin, false);
    (void)hal::gpio_detail::config(port, pin, hal::GpioMode::OutPP, hal::GpioPull::None);

    port_ = port;
    pin_ = pin;
    mode_ = Mode::Off;
    inited_ = true;

    set_mode(initial);
}

void LedBlinker::set_mode(Mode mode)
{
    if (!inited_) {
        return;
    }

    mode_ = mode;
    const std::uint32_t interval = toggle_interval_ms(mode);

    /* 契约②：即时生效；常亮立即置亮，其余先置灭，闪烁从灭相起计时 */
    hal::gpio_detail::write(port_, pin_, mode == Mode::Solid);
    if (interval != 0U) {
        next_toggle_ms_ = hal::Tick::ms() + interval;
    }
}

LedBlinker::Mode LedBlinker::mode() const
{
    return mode_;
}

void LedBlinker::poll()
{
    const std::uint32_t interval = toggle_interval_ms(mode_);

    if (interval == 0U) {
        return; /* 常亮/常灭：恒等操作 */
    }
    if (static_cast<std::int32_t>(hal::Tick::ms() - next_toggle_ms_) < 0) {
        return; /* 未到点 */
    }

    next_toggle_ms_ += interval;
    hal::gpio_detail::toggle(port_, pin_);
}

void LedBlinker::tick_1ms()
{
    /* Breath 渲染：每 1ms 一个 PWM 子相位（ISR 上下文，只写 GPIO）。
       %3000 由编译器优化为乘法-移位序列，无除法指令。 */
    if (mode_ != Mode::Breath3s) {
        return;
    }

    const std::uint32_t phase = hal::Tick::ms() % k_breath_period_ms;
    bool on = false;

    if (phase < 2000U) { /* 前 2s：渐亮/渐暗；后 1s：灭 */
        const std::uint32_t ramp = (phase < k_breath_ramp_ms) ? phase : (1999U - phase);
        const std::uint32_t level = (ramp / 100U) + 1U;

        if (level >= k_breath_min_level) { /* <30% 占空比视为灭（消除低亮度闪烁感） */
            on = (phase % k_breath_pwm_ms) < level;
        }
    }

    hal::gpio_detail::write(port_, pin_, on);
}

} // namespace hal
