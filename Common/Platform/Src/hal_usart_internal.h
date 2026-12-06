/**
 * @file    hal_usart_internal.h
 * @brief   hal::Usart 拆分编译单元之间的内部桥（不对 Platform 之外公开）
 *
 * hal_usart.cpp（主路径/四路中断）与 hal_usart_autobaud.cpp（自适应波特率）
 * 共同实现 hal::UsartBase；本头只承载两 TU 共用的编译期常量。状态全部为
 * UsartBase 实例成员（hal_usart.hpp）；ISR 锁存豁免清单见 hal_usart.cpp 文件头。
 */

#pragma once

#include <cstdint>

namespace hal
{
namespace usart_detail
{

constexpr std::uint32_t k_brr_max = 0xFFFFU;          /**< BRR 寄存器位宽上限（除数最大值） */
constexpr std::uint32_t k_autobaud_min_cycles = 200U; /**< 自适应测量最小位宽（mcycle，防噪声窄脉冲） */

} // namespace usart_detail
} // namespace hal
