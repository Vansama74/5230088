//============================================================================
// QP/C++ QK port implementation for CH32V407 (WCH PFIC, RV32IMAC)
//
// 自研端口（GPL 许可下的工程实现，结构参照 QP 官方 arm-cm/qk 端口，
// 软件中断机制镜像本项目已验证的 WCH FreeRTOS 移植 portASM.S）：
//  - 临界区：mstatus.MIE 保存-恢复（支持嵌套，单静态 LIFO 配对）；
//  - 抢占：ISR 内 QK_ISR_EXIT() 检测到更高优先级 AO 就绪时挂起
//    Software_IRQn（优先级 0xF0 最低，PFIC 不嵌套时在所有外设 ISR 之后
//    进入）；SW_Handler 保存全部上下文后运行 QK::activate_()；
//  - 单栈：SW_Handler 不切换 ISR 栈，与被抢占的 AO 共用主栈（QK 模型）。
//============================================================================
#define QP_IMPL 1U
#include "qp_port.hpp"
#include "qsafe.h"        // QP Functional Safety (FuSa) Subsystem

#include "ch32v4x7.h"     // Software_IRQn / NVIC_*（core_riscv.h 由芯片头引入）

extern "C" {

volatile std::uint32_t qk_intNest_ = 0U;

/* 临界区保存值（单静态：临界区内中断必关、无并发、LIFO 配对） */
static volatile std::uint32_t s_crit_save = 0U;

void qk_crit_entry(void)
{
    __asm__ volatile("csrr %0, mstatus" : "=r"(s_crit_save) : : "memory");
    QF_INT_DISABLE();
}

void qk_crit_exit(void)
{
    __asm__ volatile("csrw mstatus, %0" :: "r"(s_crit_save) : "memory");
}

void qk_pend_swirq(void)
{
    NVIC_SetPendingIRQ(Software_IRQn);
}

void qk_init_c(void)
{
    /* 软件中断优先级最低（0xF0）：保证所有 kernel-aware ISR 处理完后
       才进入调度（PFIC 不嵌套配置下由硬件排队语义保证） */
    NVIC_SetPriority(Software_IRQn, 0xF0U);
    NVIC_EnableIRQ(Software_IRQn);
}

/* 从 SW_Handler 汇编进入：中断已关、qk_intNest_ 已 ++。
   QK::activate_() 要求进入/返回时中断均关闭，且 nextPrio 非零；
   mret 后若软件中断再次挂起（激活期间有新事件），重入本函数时
   nextPrio 可能已为 0（激活循环已消化），空跑一次即可。 */
void qk_activate_wrap(void)
{
    if (QP::QK::priv_.nextPrio != 0U) {
        QP::QK::activate_();
    }
}

/* --------------------------------------------------------------------------
 * SW_Handler：QK 上下文切换入口（裸函数，手工保存/恢复）。
 * 帧布局（128B，16 对齐）：0=mepc，4..116=x1/x5..x31，120=mstatus。
 * 必须保存 mepc：激活期间中断开启，嵌套中断会覆盖 mepc。
 * CSR 0x804 写 0x20 与 WCH FreeRTOS 移植 SW_Handler 一致（软件中断机制）。
 * ------------------------------------------------------------------------ */
void SW_Handler(void) __attribute__((naked, used, aligned(4)));

void SW_Handler(void)
{
    __asm__ volatile(
        "csrci mstatus, 8                \n"   /* 进入即关中断（QK 语义） */
        "addi  sp, sp, -128              \n"
        "csrr  t0, mepc                  \n"
        "sw    t0, 0(sp)                 \n"
        "sw    x1, 4(sp)                 \n"
        "sw    x5, 8(sp)                 \n"
        "sw    x6, 12(sp)                \n"
        "sw    x7, 16(sp)                \n"
        "sw    x8, 20(sp)                \n"
        "sw    x9, 24(sp)                \n"
        "sw    x10, 28(sp)               \n"
        "sw    x11, 32(sp)               \n"
        "sw    x12, 36(sp)               \n"
        "sw    x13, 40(sp)               \n"
        "sw    x14, 44(sp)               \n"
        "sw    x15, 48(sp)               \n"
        "sw    x16, 52(sp)               \n"
        "sw    x17, 56(sp)               \n"
        "sw    x18, 60(sp)               \n"
        "sw    x19, 64(sp)               \n"
        "sw    x20, 68(sp)               \n"
        "sw    x21, 72(sp)               \n"
        "sw    x22, 76(sp)               \n"
        "sw    x23, 80(sp)               \n"
        "sw    x24, 84(sp)               \n"
        "sw    x25, 88(sp)               \n"
        "sw    x26, 92(sp)               \n"
        "sw    x27, 96(sp)               \n"
        "sw    x28, 100(sp)              \n"
        "sw    x29, 104(sp)              \n"
        "sw    x30, 108(sp)              \n"
        "sw    x31, 112(sp)              \n"
        "csrr  t0, mstatus               \n"
        "sw    t0, 120(sp)               \n"
        /* 注意：不写 CSR 0x804（HW_POPDM_CTLR.hw_pop_off）。
           WCH FreeRTOS 移植在 SW_Handler 里置 hw_pop_off 是为配合硬件压栈
           （hw_stk_en=1）；本工程 hw_stk_en 保持复位值 0（软件保存/恢复），
           无需该写。且实测（2026-12-03）：SW_Handler 高频（1ms）执行该写
           会诱发 EXTI10 幻影边沿，破坏非阻塞 autobaud 测量。 */
        "la    t0, qk_intNest_           \n"
        "lw    t1, 0(t0)                 \n"
        "addi  t1, t1, 1                 \n"
        "sw    t1, 0(t0)                 \n"
        "jal   qk_activate_wrap          \n"   /* 返回时中断已关 */
        "la    t0, qk_intNest_           \n"
        "lw    t1, 0(t0)                 \n"
        "addi  t1, t1, -1                \n"
        "sw    t1, 0(t0)                 \n"
        "lw    t0, 120(sp)               \n"
        "csrw  mstatus, t0               \n"
        "lw    t0, 0(sp)                 \n"
        "csrw  mepc, t0                  \n"   /* 恢复被抢占点 */
        "lw    x1, 4(sp)                 \n"
        "lw    x5, 8(sp)                 \n"
        "lw    x6, 12(sp)                \n"
        "lw    x7, 16(sp)                \n"
        "lw    x8, 20(sp)                \n"
        "lw    x9, 24(sp)                \n"
        "lw    x10, 28(sp)               \n"
        "lw    x11, 32(sp)               \n"
        "lw    x12, 36(sp)               \n"
        "lw    x13, 40(sp)               \n"
        "lw    x14, 44(sp)               \n"
        "lw    x15, 48(sp)               \n"
        "lw    x16, 52(sp)               \n"
        "lw    x17, 56(sp)               \n"
        "lw    x18, 60(sp)               \n"
        "lw    x19, 64(sp)               \n"
        "lw    x20, 68(sp)               \n"
        "lw    x21, 72(sp)               \n"
        "lw    x22, 76(sp)               \n"
        "lw    x23, 80(sp)               \n"
        "lw    x24, 84(sp)               \n"
        "lw    x25, 88(sp)               \n"
        "lw    x26, 92(sp)               \n"
        "lw    x27, 96(sp)               \n"
        "lw    x28, 100(sp)              \n"
        "lw    x29, 104(sp)              \n"
        "lw    x30, 108(sp)              \n"
        "lw    x31, 112(sp)              \n"
        "addi  sp, sp, 128               \n"
        "mret                             \n"
        : : : "memory");
}

} // extern "C"
