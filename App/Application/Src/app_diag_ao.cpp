/**
 * @file    app_diag_ao.cpp
 * @brief   DiagAO 实现：心跳汇总 + IWDG 喂狗（M3-2）；契约见 app_diag_ao.h
 *
 * 喂狗判据：启动 3s 宽限内直接喂；此后 Supervisor 与 LedAO 心跳均 ≤2s 才喂。
 * 任一源过期（或 DiagAO 自身卡死）即停喂，IWDG 5s 复位。
 */

#include "app_diag_ao.h"

#include "ao_events.hpp"
#include "hal_tick.hpp"
#include "pl_iwdg.h"
#include "pl_log.h"

namespace app {

namespace {

/* 调试观测开关（M3 看门狗专项）：调试器写 0 可模拟“AO 停喂”，
   验证 IWDG 在 5s 后复位；正常运行恒为 1。 */
volatile std::uint8_t g_diag_feed_enable = 1U;

constexpr std::uint32_t k_tick_ms = 100U;
constexpr std::uint32_t k_grace_ms = 3000U;
constexpr std::uint32_t k_fresh_ms = 2000U;
constexpr std::uint32_t k_log_ticks = 100U; /* 10s */

QP::QEvtPtr l_queue[16U];
StackType_t l_stack[256U];

std::uint8_t src_index(std::uint8_t src)
{
    return (src < 5U) ? src : 4U;
}
} // namespace

DiagAO::DiagAO()
    : QP::QActive(Q_STATE_CAST(&DiagAO::initial)), tick_(this, ao_evt::SIG_TIMEOUT, 0U)
{
}

DiagAO &DiagAO::instance()
{
    static DiagAO s_instance;

    return s_instance;
}

void DiagAO::start_ao()
{
    instance().start(static_cast<QP::QPrioSpec>(2U), l_queue, 16U, l_stack,
                     static_cast<std::uint_fast16_t>(sizeof(l_stack)));
    (void)pl_iwdg_start();
}

Q_STATE_DEF(DiagAO, initial)
{
    (void)e;

    start_ms_ = hal::Tick::ms();
    log_ticks_ = 0U;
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

            last_ms_[src_index(hb->src)] = hal::Tick::ms();
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_TIMEOUT: {
            const std::uint32_t now = hal::Tick::ms();

            pl_log_poll(); /* ISR 日志事件出环（UART 通道） */
            const std::uint32_t sup_ms = last_ms_[static_cast<std::uint8_t>(ao_evt::AoId::Supervisor)];
            const std::uint32_t led_ms = last_ms_[static_cast<std::uint8_t>(ao_evt::AoId::Led)];
            bool fresh = false;

            if ((now - start_ms_) < k_grace_ms) {
                fresh = true; /* 启动宽限：各 AO 尚未完成首轮心跳 */
            }
            else {
                fresh = ((now - sup_ms) <= k_fresh_ms) && ((now - led_ms) <= k_fresh_ms);
            }

            if (fresh && (g_diag_feed_enable != 0U)) {
                pl_iwdg_feed();
            }

            if (++log_ticks_ >= k_log_ticks) {
                log_ticks_ = 0U;
                pl_log(PL_LOG_INFO, "diag", "hb sup %lu led %lu feed %u",
                       static_cast<unsigned long>(now - sup_ms),
                       static_cast<unsigned long>(now - led_ms), fresh ? 1U : 0U);
            }
            return Q_RET_HANDLED;
        }
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app
