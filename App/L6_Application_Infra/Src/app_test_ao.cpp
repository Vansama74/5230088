/**
 * @file    app_test_ao.cpp
 * @brief   TestAO 实现（M3-4 事件化）；契约见 app_test_ao.hpp
 *
 * 事件化边界：TCP/UDP 测试不再由 TestAO 直接调用 lwIP，而是向 NetAO 投
 * SIG_NET_TCP_START / SIG_NET_UDP_START / SIG_NET_TEST_STOP；测试轮询在
 * NetAO 的 10ms RTC 内执行。TestAO 只负责串口测试模块与测试命令路由。
 */

#include "app_test_ao.hpp"

#include "ao_events.hpp"
#include "app_diag_ao.hpp"
#include "app_net_ao.hpp"
#include "app_test_registry.hpp"
#include "hal_log.hpp"

namespace app
{

namespace
{
void post_net_command(QP::QSignal sig)
{
    auto *ev = ao::new_evt<QP::QEvt>(sig);
    if (ev == nullptr)
    {
        return;
    }

    (void)ao::post(app::AoId::Test, app::AoId::Net, NetAO::instance(), ev);
}

void publish_heartbeat()
{
    auto *hb = ao::new_evt<app::EvtHeartbeat>(app::SIG_HEARTBEAT);
    if (hb == nullptr)
    {
        return;
    }

    hb->src = app::AoId::Test;
    (void)ao::post(app::AoId::Test, app::AoId::Diag, DiagAO::instance(), hb);
}

} // namespace

TestAO::TestAO()
    : AoBase<TestAO, 16U>(Q_STATE_CAST(&TestAO::initial), app::AoId::Test), tick_(this, app::SIG_TIMEOUT, 0U)
{
}

TestAO &TestAO::instance()
{
    static TestAO s_instance;

    return s_instance;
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
    switch (e->sig)
    {
    case Q_ENTRY_SIG:
        return Q_RET_HANDLED;
    case Q_EXIT_SIG:
        return Q_RET_HANDLED;
    case app::SIG_MODE_SET:
    {
        auto const *ev = Q_EVT_CAST(app::EvtMode);

        mode_ = ev->mode;
        return Q_RET_HANDLED;
    }
    case app::SIG_TEST_START:
    {
        auto const *ev = Q_EVT_CAST(app::EvtTest);

        /* enum class 穷尽 switch（-Wswitch，无 default）：新增 TestKind 必须同步补分支 */
        switch (ev->kind)
        {
        case app::TestKind::NetTcp:
            app::UartTestDriver::stop();
            post_net_command(app::SIG_NET_TCP_START);
            break;
        case app::TestKind::NetUdp:
            app::UartTestDriver::stop();
            post_net_command(app::SIG_NET_UDP_START);
            break;
        case app::TestKind::Uart:
            post_net_command(app::SIG_NET_TEST_STOP);
            app::UartTestDriver::set_mode(ev->mode);
            break;
        case app::TestKind::None:
            post_net_command(app::SIG_NET_TEST_STOP);
            app::UartTestDriver::stop();
            break;
        }
        return Q_RET_HANDLED;
    }
    case app::SIG_TEST_STOP:
        post_net_command(app::SIG_NET_TEST_STOP);
        app::UartTestDriver::stop();
        return Q_RET_HANDLED;
    case app::SIG_UART_RX:
        /* RX 桥事件：在 TestAO RTC 内从串口环取数据并做回环比对。 */
        app::UartTestDriver::on_rx();
        return Q_RET_HANDLED;
    case app::SIG_TIMEOUT:
        app::UartTestDriver::poll();
        if (++hb_ticks_ >= 100U)
        {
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
