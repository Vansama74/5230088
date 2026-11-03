/**
 * @file    pl_irq_internal.h
 * @brief   Platform 内部临界区原语；不对外暴露（Platform/Inc 不含本文件）
 *
 * 契约（改错静默致现场故障）：① 只保存/恢复 mstatus.MIE，不改变其它位；
 * ② save/restore 必须成对，临界区内不得调用 pl_delay_* 或 Flash 擦写以外的长操作。
 * 详见 docs/02_HAL_BSP接口设计.md §1.3
 */

#pragma once

#include <stdint.h>

static inline uint32_t pl_irq_save(void)
{
    uint32_t mstatus = 0U;

    __asm__ volatile("csrrci %0, mstatus, 8" : "=r"(mstatus) : : "memory");
    return mstatus;
}

static inline void pl_irq_restore(uint32_t mstatus)
{
    __asm__ volatile("csrw mstatus, %0" : : "r"(mstatus) : "memory");
}
