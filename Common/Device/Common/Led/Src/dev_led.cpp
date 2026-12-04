/**
 * @file    dev_led.cpp
 * @brief   led::Led 对象实现：两灯独立模式状态机；契约见 dev_led.h
 *
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §4.1、docs/②架构契约/②接口契约.md §3.2
 */

#include "dev_led.h"

#include "board_pins.h"
#include "hal_gpio.hpp"
#include "initcall.h"
#include "hal_tick.hpp"

namespace dev {
namespace {

constexpr std::uint8_t mode_bit(LedMode m)
{
    return static_cast<std::uint8_t>(1U << static_cast<std::uint8_t>(m));
}

constexpr std::uint8_t k_stat_mask = mode_bit(LedMode::Off) | mode_bit(LedMode::Solid) |
                                     mode_bit(LedMode::Blink500ms) | mode_bit(LedMode::Blink2s) |
                                     mode_bit(LedMode::Breath2s);
constexpr std::uint8_t k_run_mask = mode_bit(LedMode::Off) | mode_bit(LedMode::Heartbeat1s) |
                                     mode_bit(LedMode::Blink2s) | mode_bit(LedMode::Breath2s);

void led_initcall(void)
{
    Led::init_driver();
}

} // namespace

Led &Led::stat()
{
    /* 函数内静态：构造私有、零初始化；无运行时构造副作用 */
    static Led s_stat{static_cast<std::uint8_t>(BOARD_LED_STAT_PORT), BOARD_LED_STAT_PIN,
                      k_stat_mask};

    return s_stat;
}

Led &Led::run()
{
    static Led s_run{static_cast<std::uint8_t>(BOARD_LED_RUN_PORT), BOARD_LED_RUN_PIN,
                     k_run_mask};

    return s_run;
}

std::uint32_t Led::toggle_interval_ms(LedMode mode)
{
    switch (mode) {
        case LedMode::Blink500ms:
            return 250U; /* 周期 500ms，亮灭各半 */
        case LedMode::Blink2s:
            return 1000U;
        case LedMode::Heartbeat1s:
            return 500U; /* 周期 1s */
        default:
            return 0U;
    }
}

void Led::set(LedMode mode)
{
    std::uint32_t interval = 0U;

    /* 契约③：只接受本灯允许的模式子集，非法归一为 Off */
    if ((valid_mask_ & mode_bit(mode)) == 0U) {
        mode = LedMode::Off;
    }

    mode_ = mode;
    interval = toggle_interval_ms(mode);

    /* 契约②：即时生效；常亮立即置亮，其余先置灭，闪烁从灭相起计时 */
    hal::gpio_detail::write(port_, pin_, mode == LedMode::Solid);
    if (interval != 0U) {
        next_toggle_ms_ = hal::Tick::ms() + interval;
    }
}

void Led::poll()
{
    std::uint32_t interval = toggle_interval_ms(mode_);

    if (interval == 0U) {
        return; /* 常亮/常灭：恒等操作 */
    }
    if (static_cast<std::int32_t>(hal::Tick::ms() - next_toggle_ms_) < 0) {
        return; /* 未到点 */
    }

    next_toggle_ms_ += interval;
    hal::gpio_detail::toggle(port_, pin_);
}

void Led::breath_tick_1ms()
{
    /* 呼吸渲染：每 1ms 一个 PWM 子相位。周期 3s：渐亮 1s + 渐暗 1s + 灭 1s。
       PWM 10ms 周期（100Hz）、10 级亮度、每级 100ms。
       最低亮度门槛：低于 3 级（30% 占空比）直接熄灭——低占空比短脉冲
       （1~2ms 亮）在视觉上有闪烁感（2026-12-04 板上实测）。
       %3000 由编译器优化为乘法-移位序列，无除法指令。 */
    const std::uint32_t phase = hal::Tick::ms() % 3000U;
    bool on = false;

    if (phase < 2000U) { /* 前 2s：渐亮/渐暗；后 1s：灭 */
        const std::uint32_t ramp = (phase < 1000U) ? phase : (1999U - phase);
        const std::uint32_t level = (ramp / 100U) + 1U;

        if (level >= 3U) { /* <30% 占空比视为灭（消除低亮度闪烁感） */
            on = (phase % 10U) < level;
        }
    }

    if (Led::run().mode_ == LedMode::Breath2s) {
        hal::gpio_detail::write(Led::run().port_, Led::run().pin_, on);
    }
    if (Led::stat().mode_ == LedMode::Breath2s) {
        hal::gpio_detail::write(Led::stat().port_, Led::stat().pin_, on);
    }
}

void Led::init_driver()
{
    /* 契约①：先写目标电平再切输出模式，避免毛刺 */
    Led &stat_led = stat();
    Led &run_led = run();

    hal::gpio_detail::write(stat_led.port_, stat_led.pin_, false);
    (void)hal::gpio_detail::config(stat_led.port_, stat_led.pin_, hal::GpioMode::OutPP,
                                   hal::GpioPull::None);
    hal::gpio_detail::write(run_led.port_, run_led.pin_, false);
    (void)hal::gpio_detail::config(run_led.port_, run_led.pin_, hal::GpioMode::OutPP,
                                   hal::GpioPull::None);

    stat_led.mode_ = LedMode::Off;
    run_led.mode_ = LedMode::Off;
}

hw_dev_initcall(led_initcall);

} // namespace dev
