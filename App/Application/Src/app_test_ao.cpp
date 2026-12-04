/**
 * @file    app_test_ao.cpp
 * @brief   TestAO 实现（M3-4 事件化）；契约见 app_test_ao.h
 *
 * 事件化边界：TCP/UDP 测试不再由 TestAO 直接调用 lwIP，而是向 NetAO 投
 * SIG_NET_TCP_START / SIG_NET_UDP_START / SIG_NET_TEST_STOP；测试轮询在
 * NetAO 的 10ms RTC 内执行。TestAO 只负责串口测试模块与测试命令路由。
 */

#include "app_test_ao.h"

#include "ao_events.hpp"
#include "app_diag_ao.h"
#include "app_net_ao.h"
#include "app_uart_test.h"
#include "hal_log.hpp"

namespace app {

namespace {
QP::QEvtPtr l_queue[16U];

void post_net_command(QP::QSignal sig)
{
    auto *ev = ao::new_evt<QP::QEvt>(sig);
    if (ev == nullptr) {
        return;
    }

    (void)ao::post(ao_evt::AoId::Test, ao_evt::AoId::Net, NetAO::instance(), ev);
}

void publish_heartbeat()
{
    auto *hb = ao::new_evt<ao_evt::EvtHeartbeat>(ao_evt::SIG_HEARTBEAT);
    if (hb == nullptr) {
        return;
    }

    hb->src = static_cast<std::uint8_t>(ao_evt::AoId::Test);
    hb->stack_free_words = 0U; /* QK 单栈：水位由 Diag 统一观测 */
    (void)ao::post(ao_evt::AoId::Test, ao_evt::AoId::Diag, DiagAO::instance(), hb);
}

} // namespace

TestAO::TestAO()
    : AoBase(Q_STATE_CAST(&TestAO::initial), ao_evt::AoId::Test),
      tick_(this, ao_evt::SIG_TIMEOUT, 0U)
{
}

TestAO &TestAO::instance()
{
    static TestAO s_instance;

    return s_instance;
}

void TestAO::start_ao()
{
    /* QK：单栈内核，栈参数必须为空 */
    instance().start(static_cast<QP::QPrioSpec>(6U), l_queue, 16U, nullptr, 0U);
    ao::stats::set_queue_len(ao_evt::AoId::Test, 16U);
}

Q_STATE_DEF(TestAO, initial)
{
    (void)e;

    mode_ = 0xFFU;
    hb_ticks_ = 0U;
    tick_.armX(10U, 10U);

    return tran(Q_STATE_CAST(&TestAO::running));
}

Q_STATE_DEF(TestAO, running)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
            return Q_RET_HANDLED;
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_MODE_SET: {
            auto const *ev = Q_EVT_CAST(ao_evt::EvtMode);

            mode_ = ev->mode;
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_TEST_START: {
            auto const *ev = Q_EVT_CAST(ao_evt::EvtTest);
            const auto kind = static_cast<ao_evt::TestKind>(ev->kind);

            if (kind == ao_evt::TestKind::NetTcp) {
                app_uart_test_stop();
                post_net_command(ao_evt::SIG_NET_TCP_START);
            }
            else if (kind == ao_evt::TestKind::NetUdp) {
                app_uart_test_stop();
                post_net_command(ao_evt::SIG_NET_UDP_START);
            }
            else if (kind == ao_evt::TestKind::Uart) {
                post_net_command(ao_evt::SIG_NET_TEST_STOP);
                app_uart_test_set_mode(ev->mode);
            }
            else {
                post_net_command(ao_evt::SIG_NET_TEST_STOP);
                app_uart_test_stop();
            }
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_TEST_STOP:
            post_net_command(ao_evt::SIG_NET_TEST_STOP);
            app_uart_test_stop();
            return Q_RET_HANDLED;
        case ao_evt::SIG_UART_RX:
            /* RX 桥事件：在 TestAO RTC 内从串口环取数据并做回环比对。 */
            app_uart_test_on_rx();
            return Q_RET_HANDLED;
        case ao_evt::SIG_TIMEOUT:
            app_uart_test_poll();
            if (++hb_ticks_ >= 100U) {
                hb_ticks_ = 0U;
                publish_heartbeat();
            }
            return Q_RET_HANDLED;
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app
