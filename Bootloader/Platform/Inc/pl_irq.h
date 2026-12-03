/**
 * @file    pl_irq.h
 * @brief   全局中断保存/恢复与逻辑优先级到 PFIC 的映射
 *
 * 契约（改错静默致现场故障）：① 临界区只用 save/restore 成对，禁嵌套 disable/enable；
 * ② 临界区内禁 pl_log、pl_delay_*、Flash 擦写与任何等待；
 * ③ pl_irq_set_priority 只在初始化阶段调用；④ 模块只传 pl_irq_prio_t。
 * 详见 docs/02_HAL_BSP接口设计.md §1.3
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

#include "err_code.h"

typedef enum {
    PL_IRQ_PRIO_ETH     = 0,    /**< 最高：以太网 */
    PL_IRQ_PRIO_UART_RX = 1,    /**< 串口接收 */
    PL_IRQ_PRIO_TICK    = 2,    /**< 1ms 节拍 */
    PL_IRQ_PRIO_DMA     = 3,    /**< DMA */
    PL_IRQ_PRIO_SLOW    = 4,    /**< SPI/ADC/DAC/其它 */
    PL_IRQ_PRIO_COUNT
} pl_irq_prio_t;

/** @brief 初始化：PFIC 保持复位默认（不嵌套、4 位优先级）；幂等。 */
void pl_irq_init(void);

/** @brief 关全局中断并返回先前 mstatus 状态。 */
static inline uint32_t pl_irq_save(void)
{
    uint32_t mstatus = 0U;

    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(mstatus) : : "memory");
    return mstatus;
}

/** @brief 恢复 pl_irq_save 返回的状态。 */
static inline void pl_irq_restore(uint32_t mstatus)
{
    __asm__ volatile("csrw mstatus, %0" : : "r"(mstatus) : "memory");
}

/** @brief 关全局中断（不保存状态）。 */
static inline void pl_irq_disable(void)
{
    __asm__ volatile("csrci mstatus, 8" : : : "memory");
}

/** @brief 开全局中断。 */
static inline void pl_irq_enable(void)
{
    __asm__ volatile("csrsi mstatus, 8" : : : "memory");
}

/**
 * @brief  设置逻辑中断优先级；数值到 PFIC 的映射集中在本模块。
 * @param  irq    芯片头文件的 *_IRQn 值。
 * @param  level  逻辑优先级 PL_IRQ_PRIO_*。
 * @return ERR_OK；level 越界 ERR_PARAM。
 */
err_t pl_irq_set_priority(uint16_t irq, pl_irq_prio_t level);

/** @brief 使能一个外设中断。 */
err_t pl_irq_enable_irq(uint16_t irq);

/** @brief 禁用一个外设中断。 */
err_t pl_irq_disable_irq(uint16_t irq);

#ifdef __cplusplus
}
#endif
