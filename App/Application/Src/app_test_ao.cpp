/**
 * @file    app_test_ao.cpp
 * @brief   TestAO 实现（M3-4）；契约见 app_test_ao.h
 */

#include "app_test_ao.h"

#include "ao_events.hpp"
#include "app_diag_ao.h"
#include "app_net_test.h"
#include "app_uart_test.h"

namespace app {

namespace {
constexpr std::uint32_t k_tick_ms = 10U;
constexpr std::uint32_t k_hb_ticks = 100U; /* 1s */

QP::QEvtPtr l_queue[16U];
StackType_t l_stack[384U];
} // namespace

TestAO::TestAO()
    : QP::QActive(Q_STATE_CAST(&TestAO::initial)), tick_(this, ao_evt::SIG_TIMEOUT, 0U)
{
}

TestAO &TestAO::instance()
{
    static TestAO s_instance;

    return s_instance;
}

void TestAO::start_ao()
{
    instance().start(static_cast<QP::QPrioSpec>(6U), l_queue, 16U, l_stack,
                     static_cast<std::uint_fast16_t>(sizeof(l_stack)));
}

Q_STATE_DEF(TestAO, initial)
{
    (void)e;

    tick_.armX(k_tick_ms, k_tick_ms);

    return tran(Q_STATE_CAST(&TestAO::running));
}

Q_STATE_DEF(TestAO, running)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
            return Q_RET_HANDLED;
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_TIMEOUT:
            app_net_test_poll();
            app_uart_test_poll();
            if (++hb_ticks_ >= k_hb_ticks) {
                hb_ticks_ = 0U;
                auto *hb = Q_NEW(ao_evt::EvtHeartbeat, ao_evt::SIG_HEARTBEAT);
                if (hb != nullptr) {
                    hb->src = static_cast<std::uint8_t>(ao_evt::AoId::Test);
                    if (!DiagAO::instance().postx_(hb, QP::QF::NO_MARGIN, nullptr)) {
                        QP::QF::gc(hb);
                    }
                }
            }
            return Q_RET_HANDLED;
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app
