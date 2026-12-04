/**
 * @file    app_diag_ao.cpp
 * @brief   DiagAO 实现：心跳汇总 + IWDG 喂狗 + 统计/追踪转储（M3-2/M3 补齐）
 *
 * 喂狗判据：启动 3s 宽限内直接喂；此后 Supervisor/Led/Test/Net 四路心跳均
 * ≤3s 才喂。任一源过期（或 DiagAO 自身卡死）即停喂，IWDG 5s 复位。
 * 10s 汇总心跳年龄、各 AO 栈水位、事件池/队列丢弃与队列高水位。
 */

#include "app_diag_ao.h"

#include "ao_events.hpp"
#include "ao_stats.hpp"
#include "app_iap.h"
#include "hal_tick.hpp"
#include "hal_iwdg.hpp"
#include "hal_log.hpp"
#include "pl_sys.h"

/* AO 专项压力自检：1=启动 3s 后执行一次事件池耗尽/队列满/注入测试。 */
#ifndef APP_AO_STRESS_TEST
#define APP_AO_STRESS_TEST (0U)
#endif

namespace app {

namespace {

/* 调试观测开关（M3 看门狗专项）：调试器写 0 可模拟“AO 停喂”，
   验证 IWDG 在 5s 后复位；正常运行恒为 1。 */
volatile std::uint8_t g_diag_feed_enable = 1U;

/* OTA 确认只做一次：3s 宽限期满且 DiagAO 存活（心跳/喂狗链路 OK）时确认 */
bool s_ota_confirmed = false;

constexpr std::uint32_t k_tick_ms = 100U;
constexpr std::uint32_t k_grace_ms = 3000U;
constexpr std::uint32_t k_fresh_ms = 3000U;
constexpr std::uint32_t k_log_ticks = 100U; /* 10s */

QP::QEvtPtr l_queue[16U];

/* QK 单栈水位：idle 时 SP 采样值（app_qp.cpp QK::onIdle 维护）与主栈顶 */
extern "C" volatile std::uint32_t g_qk_idle_sp;
extern "C" char _eusrstack[];

std::uint8_t src_index(std::uint8_t src)
{
    return (src < 5U) ? src : 4U;
}

#if (APP_AO_STRESS_TEST != 0U)
struct EvtStressLarge : QP::QEvt {
    std::uint8_t pad[140];
};

bool s_stress_done = false;

/* 一次性压力自检：耗尽三个事件池、验证池满丢弃计数、填满 DiagAO 队列。 */
void run_stress(DiagAO &me)
{
    QP::QEvt *small[32];
    QP::QEvt *medium[16];
    EvtStressLarge *large[8];
    std::uint32_t ns = 0U;
    std::uint32_t nm = 0U;
    std::uint32_t nl = 0U;
    std::uint32_t qok = 0U;
    std::uint32_t qdrop = 0U;

    while (ns < 32U) {
        auto *e = ao::new_evt<QP::QEvt>(ao_evt::SIG_FEED_DOG);
        if (e == nullptr) {
            break;
        }
        small[ns++] = e;
    }
    while (nm < 16U) {
        auto *e = ao::new_evt<ao_evt::EvtUartRx>(ao_evt::SIG_UART_RX);
        if (e == nullptr) {
            break;
        }
        medium[nm++] = e;
    }
    while (nl < 8U) {
        auto *e = ao::new_evt<EvtStressLarge>(ao_evt::SIG_FEED_DOG);
        if (e == nullptr) {
            break;
        }
        large[nl++] = e;
    }

    /* 各池再要一个：应为 nullptr 且 pool_drop 计数递增 */
    auto *x1 = ao::new_evt<QP::QEvt>(ao_evt::SIG_FEED_DOG);
    auto *x2 = ao::new_evt<ao_evt::EvtUartRx>(ao_evt::SIG_UART_RX);
    auto *x3 = ao::new_evt<EvtStressLarge>(ao_evt::SIG_FEED_DOG);
    const bool full_ok = (x1 == nullptr) && (x2 == nullptr) && (x3 == nullptr);

    for (std::uint32_t i = 0U; i < ns; i++) {
        QP::QF::gc(small[i]);
    }
    for (std::uint32_t i = 0U; i < nm; i++) {
        QP::QF::gc(medium[i]);
    }
    for (std::uint32_t i = 0U; i < nl; i++) {
        QP::QF::gc(large[i]);
    }

    /* 队列满：向自身投 32 个事件，队列深度 16，后 16 个应丢弃 */
    for (std::uint32_t i = 0U; i < 32U; i++) {
        auto *e = ao::new_evt<QP::QEvt>(ao_evt::SIG_FEED_DOG);
        if (e == nullptr) {
            break;
        }
        if (ao::post(ao_evt::AoId::Diag, ao_evt::AoId::Diag, me, e)) {
            qok++;
        }
        else {
            qdrop++;
        }
    }

    hal::Log::write(hal::Log::Level::Info, "stress", "pool %lu/%lu/%lu full %u q %lu/%lu",
           (unsigned long)ns, (unsigned long)nm, (unsigned long)nl,
           full_ok ? 1U : 0U, (unsigned long)qok, (unsigned long)qdrop);
    ao::Stats::instance().dump();
}
#endif

} // namespace

DiagAO::DiagAO()
    : AoBase(Q_STATE_CAST(&DiagAO::initial), ao_evt::AoId::Diag),
      tick_(this, ao_evt::SIG_TIMEOUT, 0U)
{
}

DiagAO &DiagAO::instance()
{
    static DiagAO s_instance;

    return s_instance;
}

void DiagAO::start_ao()
{
    /* QK：单栈内核，栈参数必须为空 */
    instance().start(static_cast<QP::QPrioSpec>(2U), l_queue, 16U, nullptr, 0U);
    ao::Stats::instance().set_queue_len(ao_evt::AoId::Diag, 16U);
    (void)hal::Iwdg::start();
}

Q_STATE_DEF(DiagAO, initial)
{
    (void)e;

    start_ms_ = hal::Tick::ms();
    log_ticks_ = 0U;
    for (std::uint8_t i = 0U; i < 5U; i++) {
        last_ms_[i] = 0U;
    }
    tick_.armX(k_tick_ms, k_tick_ms);

    return tran(Q_STATE_CAST(&DiagAO::running));
}

Q_STATE_DEF(DiagAO, running)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
            return Q_RET_HANDLED;
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_HEARTBEAT: {
            auto const *hb = Q_EVT_CAST(ao_evt::EvtHeartbeat);
            const std::uint8_t idx = src_index(hb->src);

            last_ms_[idx] = hal::Tick::ms();
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_ASSERT: {
            auto const *as = Q_EVT_CAST(ao_evt::EvtAssert);

            hal::Log::write(hal::Log::Level::Err, "diag", "qp assert %s:%u", (as->file != nullptr) ? as->file : "?",
                   (unsigned)as->line);
            pl_sys_reset();
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_TRACE_DUMP:
            ao::Stats::instance().trace_dump();
            ao::Stats::instance().dump();
            return Q_RET_HANDLED;
        case ao_evt::SIG_HEALTH_FAULT: {
            auto const *ev = Q_EVT_CAST(ao_evt::EvtHealth);

            hal::Log::write(hal::Log::Level::Warn, "diag", "health %u #%lu", (unsigned)ev->fault,
                   (unsigned long)ev->count);
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_LINK_UP: {
            auto const *ev = Q_EVT_CAST(ao_evt::EvtLink);

            hal::Log::write(hal::Log::Level::Info, "diag", "link up %uM %s%s", (unsigned)ev->mbps,
                   ev->full_duplex ? "full" : "half", ev->via_selfheal ? " selfheal" : "");
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_LINK_DOWN:
            hal::Log::write(hal::Log::Level::Warn, "diag", "link down");
            return Q_RET_HANDLED;
        case ao_evt::SIG_TIMEOUT: {
            const std::uint32_t now = hal::Tick::ms();
            const std::uint8_t sup = static_cast<std::uint8_t>(ao_evt::AoId::Supervisor);
            const std::uint8_t led = static_cast<std::uint8_t>(ao_evt::AoId::Led);
            const std::uint8_t tst = static_cast<std::uint8_t>(ao_evt::AoId::Test);
            const std::uint8_t net = static_cast<std::uint8_t>(ao_evt::AoId::Net);
            bool fresh = false;

            hal::Log::poll(); /* ISR 日志事件出环（UART 通道） */
#if (APP_AO_STRESS_TEST != 0U)
            if ((!s_stress_done) && ((now - start_ms_) >= 3000U)) {
                s_stress_done = true;
                run_stress(*this);
            }
#endif
            if ((now - start_ms_) < k_grace_ms) {
                fresh = true; /* 启动宽限：各 AO 尚未完成首轮心跳 */
            }
            else if (!s_ota_confirmed) {
                /* 3s 宽限期满且系统自检存活：确认新镜像（docs/②架构契约/③Flash分区与Bootloader.md §6.4） */
                s_ota_confirmed = true;
                app::app_ota_confirm();
            }
            else {
                fresh = ((now - last_ms_[sup]) <= k_fresh_ms) &&
                        ((now - last_ms_[led]) <= k_fresh_ms) &&
                        ((now - last_ms_[tst]) <= k_fresh_ms) &&
                        ((now - last_ms_[net]) <= k_fresh_ms);
            }

            if (fresh && (g_diag_feed_enable != 0U)) {
                hal::Iwdg::feed();
            }

            if (++log_ticks_ >= k_log_ticks) {
                log_ticks_ = 0U;
                hal::Log::write(hal::Log::Level::Info, "diag", "hb s%lu l%lu t%lu n%lu feed %u",
                       (unsigned long)(now - last_ms_[sup]), (unsigned long)(now - last_ms_[led]),
                       (unsigned long)(now - last_ms_[tst]), (unsigned long)(now - last_ms_[net]),
                       fresh ? 1U : 0U);
                {
                    /* QK 单栈水位：主栈顶 - idle SP（app_qp.cpp QK::onIdle 采样） */
                    const std::uint32_t stack_top =
                        static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(&_eusrstack[0]));
                    const std::uint32_t stack_used = (g_qk_idle_sp != 0U)
                                                         ? (stack_top - g_qk_idle_sp)
                                                         : 0U;
                    hal::Log::write(hal::Log::Level::Info, "diag", "stk %u (single)", (unsigned)stack_used);
                }
                ao::Stats::instance().dump();
            }
            return Q_RET_HANDLED;
        }
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app
