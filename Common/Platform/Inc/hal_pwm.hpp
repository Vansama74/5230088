/**
 * @file    hal_pwm.hpp
 * @brief   TIM2 四通道 PWM 芯片访问（上电停；四通道共用时基）
 *
 * 契约（改错静默致现场故障）：① 上电序列 CCER 清零后 CVR 清零（无输出）；
 * ② set 周期变化时改写 ATRLR 并启动 TIM_CEN；③ 范围校验由 dev::Pwm 承担。
 * 详见 docs/②架构契约/②接口契约.md §2.18
 */

#pragma once

#include <cstdint>

namespace hal
{

class Pwm final
{
  public:
    /** @brief 时钟使能 + PA0..PA3 AfPP + 上电停（输出 0）；幂等。 */
    static void init();

    /** @brief 设定周期/占空比；ch 1..4（PWM1..4 = PA0..PA3）。 */
    static void set(std::uint8_t ch, std::uint16_t duty, std::uint16_t period);

    /** @brief 清 CCxE；引脚保持当前电平。 */
    static void stop(std::uint8_t ch);

};

} // namespace hal
