/**
 * @file    app_supervisor_ao.cpp
 * @brief   Supervisor 实现（M3-2）；契约见 app_supervisor_ao.h
 *
 * 拨码变化 → SIG_LED_SET 投递给 LedAO；每 1s 心跳给 DiagAO。
 */

#include "app_supervisor_ao.h"

#include "ao_events.hpp"
#include "app_diag_ao.h"
#include "app_led_ao.h"
#include "dev_dipswitch.h"
#include "dev_led.h"

namespace app {

namespace {
constexpr std::uint32_t k_tick_ms = 100U;
constexpr std::uint32_t k_hb_ticks = 10U;
constexpr std::uint8_t k_mode_uart_test = 3U;

QP::QEvtPtr l_queue[16U];
StackType_t l_stack[256U];

void publish_led_modes(std::uint8_t mode)
{
    auto *ev = Q_NEW(ao_evt::EvtLed, ao_evt::SIG_LED_SET);
    if (ev == nullptr) {
        return;
    }

    ev->stat_mode = static_cast<std::uint8_t>((mode == k_mode_uart_test) ? dev::LedMode::Blink500ms
                                                                        : dev::LedMode::Solid);
    ev->run_mode = static_cast<std::uint8_t>(dev::LedMode::Heartbeat1s);
    if (!LedAO::instance().postx_(ev, QP::QF::NO_MARGIN, nullptr)) {
        QP::QF::gc(ev);
    }
}

void publish_heartbeat()
{
    auto *hb = Q_NEW(ao_evt::EvtHeartbeat, ao_evt::SIG_HEARTBEAT);
    if (hb == nullptr) {
        return;
    }

    hb->src = static_cast<std::uint8_t>(ao_evt::AoId::Supervisor);
    if (!DiagAO::instance().postx_(hb, QP::QF::NO_MARGIN, nullptr)) {
        QP::QF::gc(hb);
    }
}

} // namespace

Supervisor::Supervisor()
    : QP::QActive(Q_STATE_CAST(&Supervisor::initial)), tick_(this, ao_evt::SIG_TIMEOUT, 0U)
{
}

Supervisor &Supervisor::instance()
{
    static Supervisor s_instance;

    return s_instance;
}

void Supervisor::start_ao()
{
    instance().start(static_cast<QP::QPrioSpec>(3U), l_queue, 16U, l_stack,
                     static_cast<std::uint_fast16_t>(sizeof(l_stack)));
}

Q_STATE_DEF(Supervisor, initial)
{
    (void)e;

    mode_ = 0xFFU;
    tick_.armX(k_tick_ms, k_tick_ms);

    return tran(Q_STATE_CAST(&Supervisor::running));
}

Q_STATE_DEF(Supervisor, running)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
            return Q_RET_HANDLED;
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_TIMEOUT: {
            const std::uint8_t mode = dev::DipSwitch::instance().mode();

            if (mode != mode_) {
                mode_ = mode;
                publish_led_modes(mode);
            }

            if (++hb_ticks_ >= k_hb_ticks) {
                hb_ticks_ = 0U;
                publish_heartbeat();
            }
            return Q_RET_HANDLED;
        }
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app
