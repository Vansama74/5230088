/**
 * @file    pl_irq.cpp
 * @brief   C 兼容垫片：转发到 hal::Irq；迁移完成后删除
 */

#include "pl_irq.h"

#include "hal_irq.hpp"
#include "initcall.h"

void pl_irq_init(void)
{
    /* 复位默认即本设计口径；无分组寄存器需写 */
}

err_t pl_irq_set_priority(uint16_t irq, pl_irq_prio_t level)
{
    if (static_cast<std::uint32_t>(level) >= static_cast<std::uint32_t>(PL_IRQ_PRIO_COUNT)) {
        return ERR_PARAM;
    }

    return hal::Irq::set_priority(irq, static_cast<hal::IrqPrio>(level));
}

err_t pl_irq_enable_irq(uint16_t irq)
{
    return hal::Irq::enable_irq(irq);
}

err_t pl_irq_disable_irq(uint16_t irq)
{
    return hal::Irq::disable_irq(irq);
}

hw_pre_initcall(pl_irq_init);
