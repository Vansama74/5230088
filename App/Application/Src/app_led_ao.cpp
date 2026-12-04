/**
 * @file    app_led_ao.cpp
 * @brief   LedAO 实现与启动（M3-1/M3-2）；契约见 app_led_ao.h
 *
 * M3-2：每 1s 向 DiagAO 投递心跳；启动由 app_ao_start.cpp 统一编排。
 */

#include "app_led_ao.h"

#include "ao_events.hpp"
#include "app_diag_ao.h"
#include "dev_led.h"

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
    ao::stats::set_queue_len(ao_evt::AoId::Led, 16U);
}

Q_STATE_DEF(LedAO, initial)
{
    (void)e;

    dev::Led::stat().set(dev::LedMode::Solid);
    dev::Led::run().set(dev::LedMode::Breath2s); /* 阶段指示：App 时 RUN 2s 一次呼吸 */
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

            dev::Led::stat().set(static_cast<dev::LedMode>(ev->stat_mode));
            dev::Led::run().set(static_cast<dev::LedMode>(ev->run_mode));
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_TIMEOUT: {
            dev::Led::stat().poll();
            dev::Led::run().poll();

            if (++hb_ticks_ >= k_hb_ticks) {
                hb_ticks_ = 0U;
                auto *hb = ao::new_evt<ao_evt::EvtHeartbeat>(ao_evt::SIG_HEARTBEAT);
                if (hb != nullptr) {
                    hb->src = static_cast<std::uint8_t>(ao_evt::AoId::Led);
                    hb->stack_free_words = 0U; /* QK 单栈：水位由 Diag 统一观测 */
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
