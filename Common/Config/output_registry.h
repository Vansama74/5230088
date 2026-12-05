/**
 * @file    output_registry.h
 * @brief   设定输出编译期注册表（docs/②架构契约/①架构与总规划.md §4.14.2）
 *
 * Do/Dac/Pwm 的编译期 constexpr 描述表：业务层一次遍历拿全部输出事实
 * （类型/通道/图形映射/安全值），互锁/故障安全/降级策略在业务层按表实现
 * （#9 互锁在业务层）。与 Dac/Pwm 类内 map() 共用同一张事实。
 */

#pragma once

#include <cstdint>

namespace dev {

/** @brief 输出描述符（编译期常量表）。 */
struct OutputDesc {
    enum class Kind : std::uint8_t { Do = 0U, Dac, Pwm };

    Kind kind;
    std::uint8_t ch;        /**< 通道号（1 起） */
    std::uint8_t target;    /**< 图形映射（CH1..CH6，扩展卡 08 §0.8；Do 为 0=不适用） */
    std::uint16_t safe_val; /**< 安全态输出值（Do=位、Dac/Pwm=设定值） */
};

/** @brief 输出注册表：12 DO + 2 DAC + 4 PWM（共 18 项）。 */
inline constexpr OutputDesc k_outputs[] = {
    /* DO1..DO12（安全值 0=灭） */
    {OutputDesc::Kind::Do, 1U, 0U, 0U},  {OutputDesc::Kind::Do, 2U, 0U, 0U},
    {OutputDesc::Kind::Do, 3U, 0U, 0U},  {OutputDesc::Kind::Do, 4U, 0U, 0U},
    {OutputDesc::Kind::Do, 5U, 0U, 0U},  {OutputDesc::Kind::Do, 6U, 0U, 0U},
    {OutputDesc::Kind::Do, 7U, 0U, 0U},  {OutputDesc::Kind::Do, 8U, 0U, 0U},
    {OutputDesc::Kind::Do, 9U, 0U, 0U},  {OutputDesc::Kind::Do, 10U, 0U, 0U},
    {OutputDesc::Kind::Do, 11U, 0U, 0U}, {OutputDesc::Kind::Do, 12U, 0U, 0U},
    /* DAC1→CH1、DAC2→CH4（安全值 0=最小电流设定） */
    {OutputDesc::Kind::Dac, 1U, 1U, 0U},
    {OutputDesc::Kind::Dac, 2U, 4U, 0U},
    /* PWM1..4→CH2/CH3/CH5/CH6（安全值 0=停） */
    {OutputDesc::Kind::Pwm, 1U, 2U, 0U},
    {OutputDesc::Kind::Pwm, 2U, 3U, 0U},
    {OutputDesc::Kind::Pwm, 3U, 5U, 0U},
    {OutputDesc::Kind::Pwm, 4U, 6U, 0U},
};

/** @brief 注册表项数。 */
inline constexpr std::uint8_t k_output_count =
    static_cast<std::uint8_t>(sizeof(k_outputs) / sizeof(k_outputs[0]));

} // namespace dev
