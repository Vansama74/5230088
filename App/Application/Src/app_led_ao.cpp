/**
 * @file    app_led_ao.cpp
 * @brief   LedAO 实现与启动（M3-1/M3-2）；契约见 app_led_ao.h
 *
 * M3-2：每 1s 向 DiagAO 投递心跳；启动由 app_ao_start.cpp 统一编排。
 */

#include "app_led_ao.h"

#include "ao_events.hpp"
#include "app_diag_ao.h"
#include "app_startup.h"
#include "hal_led_blinker.hpp"

namespace app {

namespace {
constexpr std::uint32_t k_tick_ms = 100U;
constexpr std::uint32_t k_hb_ticks = 10U;  /* 10 × 100ms = 1s */

QP::QEvtPtr l_queue[16U];
} // namespace

LedAO::LedAO()
    : AoBase(Q_STATE_CAST(&LedAO::initial), ao_evt::AoId::Led), tick_(this, ao_evt::SIG_TIMEOUT, 0U)
{
}

LedAO &LedAO::instance()
{
    /* 函数内静态：首次调用必须在 QF::init 之后（由 ao_boot 保证） */
    static LedAO s_instance;

    return s_instance;
}

void LedAO::start_ao()
{
    /* QK：单栈内核，栈参数必须为空（QK 在 start 内断言 stkSto==nullptr） */
    instance().start(static_cast<QP::QPrioSpec>(4U), l_queue, 16U, nullptr, 0U);
    ao::Stats::instance().set_queue_len(ao_evt::AoId::Led, 16U);
}

Q_STATE_DEF(LedAO, initial)
{
    (void)e;

    app::Startup::stat_led().set_mode(hal::LedBlinker::Mode::Solid);
    app::Startup::run_led().set_mode(hal::LedBlinker::Mode::Breath3s); /* 阶段指示：RUN 3s 呼吸 */
    tick_.armX(k_tick_ms, k_tick_ms);

    return tran(Q_STATE_CAST(&LedAO::running));
}

Q_STATE_DEF(LedAO, running)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
            return Q_RET_HANDLED;
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_LED_SET: {
            auto const *ev = Q_EVT_CAST(ao_evt::EvtLed);

            app::Startup::stat_led().set_mode(static_cast<hal::LedBlinker::Mode>(ev->stat_mode));
            app::Startup::run_led().set_mode(static_cast<hal::LedBlinker::Mode>(ev->run_mode));
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_TIMEOUT: {
            app::Startup::stat_led().poll();
            app::Startup::run_led().poll();

            if (++hb_ticks_ >= k_hb_ticks) {
                hb_ticks_ = 0U;
                auto *hb = ao::new_evt<ao_evt::EvtHeartbeat>(ao_evt::SIG_HEARTBEAT);
                if (hb != nullptr) {
                    hb->src = static_cast<std::uint8_t>(ao_evt::AoId::Led);
                    (void)ao::post(ao_evt::AoId::Led, ao_evt::AoId::Diag, DiagAO::instance(), hb);
                }
            }
            return Q_RET_HANDLED;
        }
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app
