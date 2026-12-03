/**
 * @file    cmsis_compiler.h
 * @brief   CMSIS 编译器抽象层 RISC-V shim（wch-gcc12，rv32imac）
 *
 * 3833024 的 CMSIS-RTOS V2 包装自带的 cmsis_compiler.h GCC 分支是 ARM 专用
 * （__get_PRIMASK/__get_IPSR 等读 ARM 内核寄存器），本工程为 CH32V407 RISC-V
 * 提供等价 shim。只覆盖 cmsis_os2.c 实际用到的内建，不追求完整 CMSIS 语义。
 *
 * 与 ARM 语义的已知差异（骨架阶段约定，CMSIS API 仅任务上下文使用）：
 *  - IS_IRQ()（cmsis_os2.c 经 __get_IPSR() 判断）恒为 0：WCH PFIC 没有 IPSR
 *    等价寄存器（无「当前中断号」可见机制），osKernelGetTickCount 等接口在
 *    ISR 中调用的 FromISR 分支不会被选中。工程纪律：ISR 内不使用 CMSIS-RTOS2
 *    阻塞/内核信息接口，ISR 侧事件用 pl_log_isr/FreeRTOS FromISR API；
 *  - __disable_irq/__enable_irq/__NOP 由 WCH core_riscv.h（经 FreeRTOSConfig.h
 *    → ch32v4x7.h 引入）提供，本文件不重复定义：其 __enable_irq 用
 *    csrs/csrc mstatus,0x88（MIE|MPIE 一起操作），osKernelGetSysTimerCount 的
 *    本地关中断在 FreeRTOS 临界区内被调用时会误开 MIE——该接口本工程不用，
 *    属已知限制（同款 3833024 包装对 Cortex-M 亦要求不在临界区调用）。
 */

#ifndef __CMSIS_COMPILER_RISCV_H
#define __CMSIS_COMPILER_RISCV_H

#include <stdint.h>
#include <stddef.h>

#define __STATIC_INLINE          static inline
#define __STATIC_FORCEINLINE     static inline __attribute__((always_inline))
/* cmsis_os2.c 先含 cmsis_os2.h（已定义 __NO_RETURN）再含本文件：
   与 cmsis_os2.h 同样加 #ifndef 守卫，避免 -Werror 下重定义报错 */
#ifndef __NO_RETURN
#define __NO_RETURN              __attribute__((noreturn))
#endif
#define __USED                   __attribute__((used))
#define __WEAK                   __attribute__((weak))
#define __PACKED                 __attribute__((packed))
#define __ALIGNED(x)             __attribute__((aligned(x)))
#define __RESTRICT               __restrict
#define __UNALIGNED_UINT32(addr) (*((__attribute__((packed)) uint32_t *)(addr)))

/* 全局中断屏蔽状态：mstatus.MIE=1 → 未屏蔽（0），MIE=0 → 已屏蔽（1）。
   注意 cmsis_os2.c 的 TU 里本文件先于 core_riscv.h 被包含，只提供其没有的
   原语（__get_PRIMASK 等），__disable/__enable_irq 不在此定义。 */
__STATIC_FORCEINLINE uint32_t __get_PRIMASK(void)
{
    uint32_t mstatus = 0U;

    __asm volatile("csrr %0, mstatus" : "=r"(mstatus));
    return ((mstatus & 0x8U) != 0U) ? 0U : 1U;
}

__STATIC_FORCEINLINE void __set_PRIMASK(uint32_t priMask)
{
    if (priMask != 0U) {
        __asm volatile("csrc mstatus, %0" ::"r"(0x8U));
    } else {
        __asm volatile("csrs mstatus, %0" ::"r"(0x8U));
    }
}

/* WCH PFIC 无 IPSR 等价物：恒 0，即「永远不在中断上下文」（见文件头差异说明） */
__STATIC_FORCEINLINE uint32_t __get_IPSR(void)
{
    return 0U;
}

#endif /* __CMSIS_COMPILER_RISCV_H */
