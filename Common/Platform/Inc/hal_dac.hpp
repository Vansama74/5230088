/**
 * @file    hal_dac.hpp
 * @brief   片上 DAC 双通道芯片访问（12bit 右对齐；上电输出 0）
 *
 * 契约（改错静默致现场故障）：① 上电序列先使能通道、再写 0；② 芯片访问
 * 收敛实现内 chip access 区；③ set 不做范围校验（dev::Dac 已校验）。
 * 详见 docs/②架构契约/②接口契约.md §2.17
 */

#pragma once

#include <cstdint>

namespace hal
{

class Dac final
{
  public:
    /** @brief 时钟使能 + 双通道使能 + PA4/PA5 模拟配置 + 输出 0；幂等。 */
    static void init();

    /** @brief 12bit 右对齐设定；ch 1..2（DAC1=PA4、DAC2=PA5）。 */
    static void set(std::uint8_t ch, std::uint16_t value);

};

} // namespace hal
