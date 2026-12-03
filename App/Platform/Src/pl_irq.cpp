/**
 * @file    pl_irq.cpp
 * @brief   PFIC 优先级映射与中断使能；契约见 pl_irq.h
 *
 * 本文件实现契约 ③④；详见 docs/02_HAL_BSP接口设计.md §1.3
 */

#include "pl_irq.h"

#include <stddef.h>

#include "ch32v4x7.h"
#include "initcall.h"

/* PFIC 复位默认不嵌套：有效优先级在 IPRIOR 的 bit7:4，低 4 位保留
   （core_riscv.h NVIC_SetPriority 注释口径）；分组配置待 P0-4 实测（docs/02 §11 #2）。 */
#define PL_IRQ_HW_PRIO_SHIFT (4U)

void pl_irq_init(void)
{
    /* 复位默认即本设计口径；无分组寄存器需写 */
}

err_t pl_irq_set_priority(uint16_t irq, pl_irq_prio_t level)
{
    if ((uint32_t)level >= (uint32_t)PL_IRQ_PRIO_COUNT) {
        return ERR_PARAM;
    }

    NVIC_SetPriority((IRQn_Type)irq, (uint8_t)((uint32_t)level << PL_IRQ_HW_PRIO_SHIFT));
    return ERR_OK;
}

err_t pl_irq_enable_irq(uint16_t irq)
{
    NVIC_EnableIRQ((IRQn_Type)irq);
    return ERR_OK;
}

err_t pl_irq_disable_irq(uint16_t irq)
{
    NVIC_DisableIRQ((IRQn_Type)irq);
    return ERR_OK;
}

hw_pre_initcall(pl_irq_init);
