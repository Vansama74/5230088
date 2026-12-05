/**
 * @file    app_qp.cpp
 * @brief   QP/C++ QK 内核接入：初始化、TIM6 1ms tick、空闲与错误回调
 *
 * 契约（改错静默致现场故障）：① QF::init 必须在任何 AO 构造/启动之前调用；
 * ② tick 源唯一（TIM6 1ms 回调，QK_ISR_ENTRY/EXIT 包裹 QTimeEvt::tick）；
 * ③ Q_onError 只做记录 + 尽力投递 + 复位，禁止日志/阻塞；
 * ④ QK::onIdle 采样单栈 SP（Diag 水位观测）后 wfi。
 * 详见 docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §3.5、docs/②架构契约/②接口契约.md（附录卷 II） §1.5
 */

#include "qp_port.hpp"

#include "ao_events.hpp"
#include "ao_pool.hpp"
#include "app_diag_ao.h"
#include "app_startup.h"
#include "hal_assert.hpp"
#include "hal_clock_tree.hpp"
#include "hal_fault.hpp"
#include "hal_tick.hpp"

/* 单栈水位：QK::onIdle 采样 SP；DiagAO 按 _eusrstack - SP 换算栈用量。
   QK 单栈模型无 per-AO 栈水位（docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §QK）。 */
extern "C"
{
    volatile std::uint32_t g_qk_idle_sp = 0U;
}

/* TIM6 1ms 回调（ISR 上下文）：QK 内核 tick 源，驱动 QTimeEvt。
   呼吸 PWM 渲染也挂本槽：只写 GPIO（先例 Usart dir_cb），
   不投事件——1ms 事件流会挤占 AO 队列导致心跳丢失/喂狗停（实证）。 */
static void qk_tick_cb(void)
{
    app::Startup::run_led().tick_1ms();
    app::Startup::stat_led().tick_1ms();
    QK_ISR_ENTRY();
    QP::QTimeEvt::tick(0U, nullptr);
    QK_ISR_EXIT();
}

extern "C"
{

    /** @brief QP 框架初始化；main 编排（app::Startup）中 hw initcall 之后调用。 */
    void app_qp_init(void)
    {
        QP::QF::init();  /* 内部经 QK_INIT() 配置软件中断（优先级/使能） */
        ao::pool_init(); /* 三尺寸静态事件池，先于任何 Q_NEW */

        (void)hal::Tick::register_1ms_aux(qk_tick_cb); /* 主槽归 hal::HseMonitor 停振监测 */
    }

    /** @brief QP 断言/错误回调（qsafe.h 声明，C 链接，不得返回）。
 *  上下文可能是任务/ISR/内核临界区：只做记录 + 复位，不打日志。
 *  现场由 hal::Fault 落 .noinit，启动时 app::Startup 统一上报。
 *  QK 下 postx_ 在任务/ISR 上下文通用（原生 QEQueue + 保存-恢复临界区）。 */
    [[noreturn]] void Q_onError(char const *const module, int const id)
    {
        hal::Fault::record_qp_assert(module, static_cast<std::uint32_t>(id));
        hal::Assert::record(module, (unsigned short)id);

        /* 尽力把断言现场投给 DiagAO（池/队列满则放弃）；随后仍立即复位，
       现场由 .noinit 记录在下次启动打印，不依赖事件是否被消费。
       门控：AO 全部启动后才允许投递（避免构造期访问未注册 AO）。 */
        if (app::Startup::ao_ready())
        {
            auto *ev = Q_NEW_X(ao_evt::EvtAssert, 0U, ao_evt::SIG_ASSERT);
            if (ev != nullptr)
            {
                ev->file = module;
                ev->line = static_cast<std::uint16_t>(id);
                if (!app::DiagAO::instance().postx_(ev, 0U, nullptr))
                {
                    QP::QF::gc(ev);
                }
            }
        }

        /* Q_onError 可能在内核临界区被调用：只允许纯内存操作 + 复位，禁止日志/阻塞 */
        hal::ClockTree::instance().reset();
        for (;;)
        {
        }
    }

} /* extern "C" */

/* ------------------------------------------------------------------------- */
/* QK/QF 内核回调（QK 内核要求应用提供） */
namespace QP
{

void QF::onStartup()
{
    /* QK 无需额外中断使能：复位后 MIE 已开，外设中断由各 hw initcall 使能 */
}

void QF::onCleanup()
{
}

void QK::onIdle()
{
    /* 采样单栈 SP（DiagAO 10s 汇总换算栈用量）。
       注意：不使用 WFI——实测 QK 下 wfi 会诱发 EXTI10 幻影
       边沿，破坏非阻塞 autobaud 测量（FreeRTOS 版 idle 同为忙等，无此问题；
       WFI 与 WCH 睡眠/VTF 机制的交互列为开放问题）。 */
    __asm__ volatile("addi %0, sp, 0" : "=r"(g_qk_idle_sp) : : "memory");
}

} // namespace QP
