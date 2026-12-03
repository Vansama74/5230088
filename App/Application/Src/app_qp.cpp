/**
 * @file    app_qp.cpp
 * @brief   QP/C++ 框架接入：初始化与 1ms tick 源（docs/09 §3.5）
 *
 * 契约（改错静默致现场故障）：① QF::init 必须在任何 AO 构造/启动之前调用；
 * ② tick 源唯一（FreeRTOS tick hook，1kHz）；③ tick hook 内只调
 *    TICK_FROM_ISR，不做业务；④ 本文件不调用 pl_log（ISR 上下文）。
 * 详见 docs/09_活动对象架构与实现方案.md §3.5、docs/10_AO架构接口设计.md §1.5
 */

#include "qp_port.hpp"

#include "ao_pool.hpp"
#include "pl_log.h"

/* 断言记录（pl_assert.c，C 链接）；Q_onError 可能在内核临界区被调用，
   只允许纯内存操作 + 复位，禁止日志/阻塞 */
extern "C" void pl_assert_record(const char *file, unsigned short line);
extern "C" void pl_sys_reset(void);

/* QP 断言现场：.noinit 跨软复位保留，启动时打印（诊断用，常驻） */
__attribute__((section(".noinit"))) volatile unsigned int s_qp_assert_count;
__attribute__((section(".noinit"))) volatile const char *s_qp_assert_mod;
__attribute__((section(".noinit"))) volatile int s_qp_assert_id;

extern "C" {

/** @brief QP 框架初始化；main() 中 hw initcall 之后、内核启动之前调用。 */
void app_qp_init(void)
{
    QP::QF::init();
    ao::pool_init();   /* 三尺寸静态事件池，先于任何 Q_NEW */

    /* 上次复位若由 QP 断言触发，打印现场（.noinit 保留） */
    if (s_qp_assert_count != 0U) {
        pl_log(PL_LOG_WARN, "qp", "last assert %s:%d count %u",
               (s_qp_assert_mod != 0) ? s_qp_assert_mod : "?",
               s_qp_assert_id, s_qp_assert_count);
        s_qp_assert_count = 0U;
    }
}

/** @brief QP 断言/错误回调（qsafe.h 声明，C 链接，不得返回）。
 *  上下文可能是任务/ISR/内核临界区：只做记录 + 复位，不打日志。 */
[[noreturn]] void Q_onError(char const * const module, int const id)
{
    s_qp_assert_mod = module;
    s_qp_assert_id = id;
    s_qp_assert_count++;
    pl_assert_record(module, (unsigned short)id);
    pl_sys_reset();
    for (;;) {
    }
}

/** @brief FreeRTOS 1ms tick hook：驱动 QP QTimeEvt（configUSE_TICK_HOOK=1）。
 *  QTimeEvt::tickFromISR 为 8.1.6 公开静态成员；port 宏 TICK_FROM_ISR 供
 *  QTimeEvt 内部实现使用，应用侧直接调用静态成员（docs/10 §1.5）。 */
void vApplicationTickHook(void)
{
    BaseType_t woken = pdFALSE;

    QP::QTimeEvt::tickFromISR(0U, &woken, nullptr);
    portEND_SWITCHING_ISR(woken);
}

} /* extern "C" */
