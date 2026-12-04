/**
 * @file    hal_irq.hpp
 * @brief   中断控制对象：临界区保存/恢复、PFIC 优先级与使能
 *
 * 契约（改错静默致现场故障）：① 临界区只用 save/restore 成对，禁嵌套 disable/enable；
 * ② 临界区内禁日志、延时、Flash 擦写与任何等待；③ 优先级只在初始化阶段设置；
 * ④ 模块只传 IrqPrio 强类型。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II）、docs/②架构契约/②接口契约.md §1.3
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal {

/** @brief 逻辑中断优先级（数值越小越高）。 */
enum class IrqPrio : std::uint8_t {
    Eth = 0,    /**< 以太网 */
    UartRx,     /**< 串口接收 */
    Tick,       /**< 1ms 节拍 */
    Dma,        /**< DMA */
    Slow,       /**< SPI/ADC/DAC/其它 */
    Count
};

/** @brief PFIC 中断控制：静态接口，无状态。 */
class Irq final {
public:
    /** @brief 关全局中断并返回先前 mstatus。 */
    static std::uint32_t save();

    /** @brief 恢复 save() 返回的状态。 */
    static void restore(std::uint32_t state);

    /** @brief 关全局中断（不保存状态）。 */
    static void disable();

    /** @brief 开全局中断。 */
    static void enable();

    /** @brief 设置逻辑优先级；level 越界返回 ERR_PARAM。 */
    static err_t set_priority(std::uint16_t irq, IrqPrio level);

    /** @brief 使能一个外设中断。 */
    static err_t enable_irq(std::uint16_t irq);

    /** @brief 禁用一个外设中断。 */
    static err_t disable_irq(std::uint16_t irq);
};

} // namespace hal
