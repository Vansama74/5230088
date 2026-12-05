/**
 * @file    hal_led_blinker.hpp
 * @brief   单灯模式引擎：Off/Solid/Blink/Heartbeat/Breath 渲染（多实例，ISR 可调）
 *
 * 契约（改错静默致现场故障）：① init 先写电平后切输出方向（防毛刺）；② set_mode
 * 即时生效：Solid 立即置亮，闪烁从灭相起计时；③ poll 由周期上下文调用（非 ISR），
 * tick_1ms 由 ISR 调（仅 Breath 渲染，只写 GPIO）；④ 模式周期为编译期常量表
 * （docs/②架构契约/①架构与总规划.md §2 #14），运行期不可配。
 * 详见 docs/②架构契约/②接口契约.md §3.2、docs/②架构契约/①架构与总规划.md §4.3
 */

#pragma once

#include <cstdint>

namespace hal {

/** @brief 单灯模式引擎（每实例一盏灯；App 用两实例 RUN/STAT，Boot/Recovery 各一）。 */
class LedBlinker final {
public:
    enum class Mode : std::uint8_t {
        Off = 0U,       /**< 常灭 */
        Solid,          /**< 常亮 */
        Blink500ms,     /**< 500ms 周期（亮灭各半；Recovery STAT 一秒两闪语义） */
        Blink2s,        /**< 2s 周期（Boot STAT） */
        Heartbeat1s,    /**< 1s 周期 */
        Breath3s,       /**< 3s 呼吸（渐亮 1s + 渐暗 1s + 灭 1s） */
    };

    /** @brief 初始化：先电平后方向（docs/②架构契约/②接口契约.md §3.1 约束 3），幂等。 */
    void init(std::uint8_t port, std::uint8_t pin, Mode initial);

    /** @brief 模式切换，即时生效；仅接受全部枚举（单灯无子集约束，子集由使用方保证）。 */
    void set_mode(Mode mode);

    /** @brief 当前模式。 */
    Mode mode() const;

    /** @brief 周期上下文调用（非 ISR）：Blink/Heartbeat 翻转渲染。 */
    void poll();

    /** @brief ISR 可调（TIM6 1ms 槽）：Breath PWM 渲染，只写 GPIO。 */
    void tick_1ms();

private:
    static std::uint32_t toggle_interval_ms(Mode mode);

    std::uint8_t port_ = 0U;
    std::uint8_t pin_ = 0U;
    Mode mode_ = Mode::Off;
    std::uint32_t next_toggle_ms_ = 0U;
    bool inited_ = false;
};

} // namespace hal
