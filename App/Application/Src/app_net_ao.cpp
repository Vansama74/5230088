/**
 * @file    app_net_ao.cpp
 * @brief   NetAO 实现（M3-3）；契约见 app_net_ao.h
 *
 * lwIP 唯一执行上下文：RX_READY/10ms tick 内批量收包与协议定时器；
 * 1s 链路轮询与按需重建；心跳给 DiagAO。
 */

#include "app_net_ao.h"

#include "ao_events.hpp"
#include "app_diag_ao.h"
#include "dev_eth.h"
#include "hal_tick.hpp"
#include "pl_eth.h"
#include "pl_net.h"

namespace app {

namespace {
constexpr std::uint32_t k_tick_ms = 10U;
constexpr std::uint32_t k_link_ms = 1000U;
constexpr std::uint32_t k_hb_ticks = 100U;      /* 100 × 10ms = 1s */
constexpr std::uint32_t k_rebuild_gap_ms = 5000U;

QP::QEvtPtr l_queue[32U];
StackType_t l_stack[512U];

/* 静态不变量事件：ISR 投递，不含载荷，不占池 */
QP::QEvt const l_rx_evt{ao_evt::SIG_RX_READY};

void post_heartbeat()
{
    auto *hb = Q_NEW(ao_evt::EvtHeartbeat, ao_evt::SIG_HEARTBEAT);
    if (hb == nullptr) {
        return;
    }

    hb->src = static_cast<std::uint8_t>(ao_evt::AoId::Net);
    if (!DiagAO::instance().postx_(hb, 1U, nullptr)) {  /* 满则丢，不触发断言 */
        QP::QF::gc(hb);
    }
}

} // namespace

NetAO::NetAO()
    : QP::QActive(Q_STATE_CAST(&NetAO::initial)), tick_(this, ao_evt::SIG_NET_TICK, 0U),
      link_(this, ao_evt::SIG_NET_LINK_POLL, 0U)
{
}

NetAO &NetAO::instance()
{
    static NetAO s_instance;

    return s_instance;
}

/* 阻塞式重启（dev_eth_restart 最长 2.3s）：期间停掉本 AO 的两个 TimeEvt，
   避免 10ms 事件灌满队列；重启后恢复。已知 RTC 债务见 docs/09 §4.2。 */
void NetAO::restart_network()
{
    NetAO &me = instance();

    me.tick_.disarm();
    me.link_.disarm();
    (void)dev_eth_restart();
    (void)me.tick_.armX(k_tick_ms, k_tick_ms);
    (void)me.link_.armX(k_link_ms, k_link_ms);
}

void NetAO::start_ao()
{
    instance().start(static_cast<QP::QPrioSpec>(5U), l_queue, 32U, l_stack,
                     static_cast<std::uint_fast16_t>(sizeof(l_stack)));
}

void NetAO::eth_rx_isr(void *ctx)
{
    BaseType_t woken = pdFALSE;

    (void)ctx;
    (void)instance().postFromISR(&l_rx_evt, 1U, &woken, nullptr);  /* 队列满则丢，不触发 QP 断言 */
    portEND_SWITCHING_ISR(woken);
}

Q_STATE_DEF(NetAO, initial)
{
    (void)e;

    /* RX 桥：ISR 只投事件；本 AO 是 lwIP 唯一执行上下文 */
    (void)pl_eth_set_rx_cb(&NetAO::eth_rx_isr, nullptr);
    tick_.armX(k_tick_ms, k_tick_ms);
    link_.armX(k_link_ms, k_link_ms);

    return tran(Q_STATE_CAST(&NetAO::running));
}

Q_STATE_DEF(NetAO, running)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
            return Q_RET_HANDLED;
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_RX_READY:
        case ao_evt::SIG_NET_TICK:
            pl_net_poll();      /* 批量收帧 + sys_check_timeouts */
            if (++hb_ticks_ >= k_hb_ticks) {
                hb_ticks_ = 0U;
                post_heartbeat();
            }
            return Q_RET_HANDLED;
        case ao_evt::SIG_NET_LINK_POLL: {
            const std::uint32_t now = hal::Tick::ms();

            dev_eth_poll_link();
            if (dev_eth_link_up()) {
                down_since_ms_ = 0U;
            }
            else if (down_since_ms_ == 0U) {
                down_since_ms_ = now;
            }
            else if ((now - down_since_ms_) >= k_rebuild_gap_ms) {
                down_since_ms_ = now;
                restart_network();   /* 已知阻塞点：分段自愈列为后续里程碑 */
            }
            return Q_RET_HANDLED;
        }
        case ao_evt::SIG_NET_REBUILD:
            restart_network();
            down_since_ms_ = 0U;
            return Q_RET_HANDLED;
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app
