/**
 * @file    eth_bridge.cpp
 * @brief   app::EthBridge 实现；契约见 eth_bridge.hpp
 *
 * rx_ready_isr：ETH 收包就绪 ISR 只投 SIG_RX_READY（NetAO RTC 内批量收包）；
 * link_cb：链路变化在 EthMac 链路轮询（NetAO 1s 节拍经 dev::Eth::poll_link）
 * 的任务上下文触发，转投 SIG_LINK_UP/DOWN 给 Supervisor/Led/Diag。
 * 失败计数统一走 ao::Stats（池耗尽/队列满，DiagAO 10s 汇总）。
 */

#include "eth_bridge.hpp"

#include "ao_events.hpp"
#include "ao_stats.hpp"
#include "app_diag_ao.hpp"
#include "app_led_ao.hpp"
#include "app_net_ao.hpp"
#include "app_supervisor_ao.hpp"
#include "eth_dev.hpp"
#include "qp_port.hpp"

namespace app
{

NetAO *EthBridge::s_net_ao = nullptr;
Supervisor *EthBridge::s_supervisor = nullptr;
LedAO *EthBridge::s_led_ao = nullptr;
DiagAO *EthBridge::s_diag_ao = nullptr;

namespace
{

void post_link(QP::QSignal sig, std::uint8_t mbps, bool full_duplex, QP::QActive &dst, AoId dst_id)
{
    auto *ev = ao::new_evt<EvtLink>(sig);
    if (ev == nullptr)
    {
        return;
    }

    ev->mbps = mbps;
    ev->full_duplex = full_duplex;
    ev->via_selfheal = false; /* 链路变化统一经 dev::Eth 回调：自愈期下降由 EthMac
                                restart_begin 的 link_cb(Down) 触发，不另发合成事件 */
    (void)ao::post(AoId::Net, dst_id, dst, ev);
}

} // namespace

void EthBridge::init(NetAO &net_ao, Supervisor &supervisor, LedAO &led_ao, DiagAO &diag_ao)
{
    s_net_ao = &net_ao;
    s_supervisor = &supervisor;
    s_led_ao = &led_ao;
    s_diag_ao = &diag_ao;

    (void)dev::Eth::instance().set_rx_ready_cb(&EthBridge::rx_ready_isr, nullptr);
    (void)dev::Eth::instance().set_link_cb(&EthBridge::link_cb, nullptr);
}

void EthBridge::rx_ready_isr(void *ctx)
{
    (void)ctx;

    QK_ISR_ENTRY();

    auto *ev = Q_NEW_X(QP::QEvt, 0U, SIG_RX_READY);
    if (ev == nullptr)
    {
        ao::Stats::instance().pool_drop(sizeof(QP::QEvt));
    }
    else if (!s_net_ao->postx_(ev, 1U, nullptr))
    {
        ao::Stats::instance().queue_drop(AoId::Net);
        QP::QF::gc(ev);
    }

    QK_ISR_EXIT();
}

void EthBridge::link_cb(hal::LinkState link, void *ctx)
{
    (void)ctx;

    const bool up = (link != hal::LinkState::Down);
    const std::uint8_t mbps = up ? static_cast<std::uint8_t>(dev::Eth::instance().link_mbps()) : 0U;
    const bool full_duplex = up ? dev::Eth::instance().link_full_duplex() : false;
    const QP::QSignal sig = up ? SIG_LINK_UP : SIG_LINK_DOWN;

    /* 每个目标 AO 一份载荷（事件不得跨队列共享）；失败经 ao::post 计数并回收 */
    post_link(sig, mbps, full_duplex, *s_supervisor, AoId::Supervisor);
    post_link(sig, mbps, full_duplex, *s_led_ao, AoId::Led);
    post_link(sig, mbps, full_duplex, *s_diag_ao, AoId::Diag);
}

} // namespace app
