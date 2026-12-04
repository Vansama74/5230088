//============================================================================
// QP/C++ Real-Time Event Framework (RTEF)
//
// 自研端口：QP/C++ 8.1.6 QK 单栈抢占内核 → CH32V407（WCH PFIC，RV32IMAC）
//
// 本端口依据（GPL 许可下的工程实现，非官方文件）：
//  - 结构参照 QP 官方 ports/arm-cm/qk/gnu（QK 激活模型、ISR 契约）
//  - 中断/临界区写法参照 QP/C 官方 ports/risc-v/qv/gnu（mstatus.MIE 保存-恢复）
//  - 软件中断机制镜像本项目已验证的 WCH FreeRTOS 移植（SW_Handler/CSR 0x804）
//
// 模型（docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §QK）：
//  - 单栈：所有 AO 与 ISR 共用主栈（自 _eusrstack 向下，约 53KB）；
//  - 抢占：ISR 尾部 QK_ISR_EXIT() 查 QK::sched_()，需要时挂起 Software_IRQn
//    （优先级最低 0xF0），SW_Handler 保存现场后运行 QK::activate_()；
//  - 事件队列：QP 原生 QEQueue（qf_actq.cpp），无 RTOS 队列；
//  - tick：TIM6 1ms（hal::Tick 回调），QK_ISR_ENTRY 后调 QTimeEvt::tick()。
//============================================================================
#ifndef QP_PORT_HPP_
#define QP_PORT_HPP_

#include <cstdint>        // Exact-width types. C++11 Standard
#include <array>          // std::array<> template. C++11 Standard
#include "qp_config.hpp"  // QP configuration from the application

// no-return function specifier (C++11 Standard)
#define Q_NORETURN  [[ noreturn ]] void

// static assertion (C++11 Standard)
#define Q_ASSERT_STATIC(expr_)  static_assert((expr_), "QP static assert")

// QActive customization for QK (native QP queue, no thread object)
#define QACTIVE_EQUEUE_TYPE     QEQueue
#define QACTIVE_THREAD_TYPE     void const *

// interrupt disabling/enabling policy: mstatus.MIE (bit 3)
#define QF_INT_DISABLE()      __asm__ volatile("csrc mstatus, 8" ::: "memory")
#define QF_INT_ENABLE()       __asm__ volatile("csrs mstatus, 8" ::: "memory")

// QF critical section: save-and-restore, nesting-safe (single static, LIFO;
// no preemption possible inside a critical section)
#define QF_CRIT_STAT
#define QF_CRIT_ENTRY()       qk_crit_entry()
#define QF_CRIT_EXIT()        qk_crit_exit()
#define QF_CRIT_EST()         qk_crit_entry()
#define QF_CRIT_EXIT_NOP()    __asm__ volatile("nop" ::: "memory")

// Efficient log2(): RV32IMAC has no Zbb, __builtin_clz is expanded by libgcc
#define QF_LOG2(n_) \
    (static_cast<std::uint32_t>(32U - static_cast<std::uint32_t>(__builtin_clz(static_cast<std::uint32_t>(n_)))))

// ISR context detection: nesting counter maintained by QK_ISR_ENTRY/EXIT
// and by the SW_Handler assembly entry/exit.
extern "C" volatile std::uint32_t qk_intNest_;

#define QK_ISR_CONTEXT_()  (qk_intNest_ != 0U)

#define QK_ISR_ENTRY()  do {                              \
    QF_INT_DISABLE();                                     \
    qk_intNest_++;                                        \
} while (false)

#define QK_ISR_EXIT()  do {                               \
    if (QP::QK::sched_() != 0U) {                         \
        qk_pend_swirq();    /* 挂起软件中断（最低优先级） */ \
    }                                                     \
    qk_intNest_--;                                        \
    QF_INT_ENABLE();                                      \
} while (false)

// initialization of the QK kernel
#define QK_INIT()     qk_init_c()

// include files -------------------------------------------------------------
#include "qequeue.hpp"   // QK kernel uses the native QP event queue
#include "qmpool.hpp"    // QK kernel uses the native QP memory pool
#include "qp.hpp"        // QP framework
#include "qk.hpp"        // QK kernel

// prototypes
extern "C" {

void qk_crit_entry(void);
void qk_crit_exit(void);
void qk_pend_swirq(void);
void qk_init_c(void);

/** @brief 软件中断入口（汇编实现；startup 向量表 SW_Handler 强符号）。 */
void SW_Handler(void);

} // extern "C"

#endif // QP_PORT_HPP_
