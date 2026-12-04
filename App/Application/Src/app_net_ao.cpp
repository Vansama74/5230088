/**
 * @file    app_net_ao.cpp
 * @brief   NetAO 实现（M3-3/M3 遗留项补齐）；契约见 app_net_ao.h
 *
 * lwIP 唯一执行上下文：RX_READY/10ms tick 内批量收包、协议定时器与网络测试；
 * 1s 链路轮询与健康检查；故障或 REBUILD 请求进入 RESTARTING，由 10ms tick
 * 分段推进 MAC/PHY 重建，每步 ≤10ms，不在 RTC 内阻塞等待自协商。
 */

#include "app_net_ao.h"

#include "ao_events.hpp"
#include "app_diag_ao.h"
#include "app_iap.h"
#include "app_net_test.h"
#include "svc_net.hpp"
#include "app_supervisor_ao.h"
#include "dev_eth.h"
#include "eth_dev.hpp"
#include "hal_tick.hpp"
#include "hal_log.hpp"

/* QDEFER 自检：1=每次进入 RESTARTING 时自投一个无害 SIG_NET_TEST_STOP，
   验证 defer/recall 路径；正常构建保持 0。 */
#ifndef APP_NET_QDEFER_TEST
#define APP_NET_QDEFER_TEST (0U)
#endif

namespace app {

namespace {
constexpr std::uint32_t k_tick_ms = 10U;
constexpr std::uint32_t k_link_ms = 1000U;
constexpr std::uint32_t k_hb_ticks = 100U;      /* 100 × 10ms = 1s */
constexpr std::uint32_t k_backoff_min_ms = 5000U;
constexpr std::uint32_t k_backoff_max_ms = 60000U;

QP::QEvtPtr l_queue[32U];
QP::QEvtPtr l_defer_buf[8U];

/* 静态不变量事件：ISR 投递，不含载荷，不占池 */
QP::QEvt const l_rx_evt{ao_evt::SIG_RX_READY};

void post_heartbeat()
{
    auto *hb = ao::new_evt<ao_evt::EvtHeartbeat>(ao_evt::SIG_HEARTBEAT);
    if (hb == nullptr) {
        return;
    }

    hb->src = static_cast<std::uint8_t>(ao_evt::AoId::Net);
    (void)ao::post(ao_evt::AoId::Net, ao_evt::AoId::Diag, DiagAO::instance(), hb);
}

const char *health_name(std::uint8_t fault)
{
    switch (static_cast<pl_eth_health_t>(fault)) {
        case PL_ETH_HEALTH_RX_STALL:
            return "rx-stall";
        case PL_ETH_HEALTH_TX_STALL:
            return "tx-stall";
        case PL_ETH_HEALTH_PHY:
            return "phy";
        case PL_ETH_HEALTH_DMA_FATAL:
            return "dma-fatal";
        default:
            return "none";
    }
}

} // namespace

NetAO::NetAO()
    : AoBase(Q_STATE_CAST(&NetAO::initial), ao_evt::AoId::Net),
      tick_(this, ao_evt::SIG_NET_TICK, 0U), link_(this, ao_evt::SIG_NET_LINK_POLL, 0U)
{
    defer_q_.init(l_defer_buf, 8U);
}

NetAO &NetAO::instance()
{
    static NetAO s_instance;

    return s_instance;
}

void NetAO::start_ao()
{
    /* QK：单栈内核，栈参数必须为空 */
    instance().start(static_cast<QP::QPrioSpec>(5U), l_queue, 32U, nullptr, 0U);
    ao::Stats::instance().set_queue_len(ao_evt::AoId::Net, 32U);
}

void NetAO::eth_rx_isr(void *ctx)
{
    (void)ctx;

    QK_ISR_ENTRY();
    (void)instance().postx_(&l_rx_evt, 1U, nullptr);  /* 队列满则丢，不触发 QP 断言 */
    QK_ISR_EXIT();
}

void NetAO::publish_link(bool up, bool via_selfheal)
{
    auto *ev = ao::new_evt<ao_evt::EvtLink>(up ? ao_evt::SIG_LINK_UP : ao_evt::SIG_LINK_DOWN);

    if (ev == nullptr) {
        return;
    }

    const std::uint8_t mbps = up ? static_cast<std::uint8_t>(dev::Eth::instance().link_mbps()) : 0U;
    const bool full_duplex = up ? dev::Eth::instance().link_full_duplex() : false;

    ev->mbps = mbps;
    ev->full_duplex = full_duplex;
    ev->via_selfheal = via_selfheal;
    (void)ao::post(ao_evt::AoId::Net, ao_evt::AoId::Supervisor, Supervisor::instance(), ev);

    auto *diag_ev = ao::new_evt<ao_evt::EvtLink>(up ? ao_evt::SIG_LINK_UP : ao_evt::SIG_LINK_DOWN);
    if (diag_ev != nullptr) {
        diag_ev->mbps = mbps;
        diag_ev->full_duplex = full_duplex;
        diag_ev->via_selfheal = via_selfheal;
        (void)ao::post(ao_evt::AoId::Net, ao_evt::AoId::Diag, DiagAO::instance(), diag_ev);
    }
}

void NetAO::publish_health(std::uint8_t fault, std::uint32_t count)
{
    auto *ev = ao::new_evt<ao_evt::EvtHealth>(ao_evt::SIG_HEALTH_FAULT);
    if (ev == nullptr) {
        return;
    }

    ev->fault = fault;
    ev->count = count;
    (void)ao::post(ao_evt::AoId::Net, ao_evt::AoId::Supervisor, Supervisor::instance(), ev);

    auto *diag_ev = ao::new_evt<ao_evt::EvtHealth>(ao_evt::SIG_HEALTH_FAULT);
    if (diag_ev != nullptr) {
        diag_ev->fault = fault;
        diag_ev->count = count;
        (void)ao::post(ao_evt::AoId::Net, ao_evt::AoId::Diag, DiagAO::instance(), diag_ev);
    }
}

void NetAO::tick_services()
{
    svc::Net::instance().poll(0U);
    app_net_test_poll();
    app::IapService::instance().poll(); /* 0E 会话：超时/延迟复位（NetAO RTC） */

    if (++hb_ticks_ >= k_hb_ticks) {
        hb_ticks_ = 0U;
        post_heartbeat();
    }
}

void NetAO::begin_restart()
{
    const std::uint32_t now = hal::Tick::ms();

    if (restart_begun_ || ((std::int32_t)(now - restart_due_ms_) < 0)) {
        return;
    }

    restart_count_++;
    const err_t err = dev::Eth::instance().restart_begin();

    if (err == ERR_OK) {
        restart_begun_ = true;
        hal::Log::write(hal::Log::Level::Warn, "eth", "selfheal restart #%lu", (unsigned long)restart_count_);
        return;
    }

    hal::Log::write(hal::Log::Level::Err, "eth", "selfheal begin failed %d", (int)err);
    restart_due_ms_ = now + restart_backoff_ms_;
    restart_backoff_ms_ = (restart_backoff_ms_ < (k_backoff_max_ms / 2U))
                              ? (restart_backoff_ms_ * 2U)
                              : k_backoff_max_ms;
}

NetAO::CmdResult NetAO::handle_common_cmd(const QP::QEvt *e)
{
    switch (e->sig) {
        case ao_evt::SIG_NET_REBUILD:
            return CmdResult::Restart;
        case ao_evt::SIG_NET_TCP_START:
            app_net_test_set_mode(ao_evt::TestKind::NetTcp);
            return CmdResult::Handled;
        case ao_evt::SIG_NET_UDP_START:
            app_net_test_set_mode(ao_evt::TestKind::NetUdp);
            return CmdResult::Handled;
        case ao_evt::SIG_NET_TCP_STOP:
        case ao_evt::SIG_NET_TEST_STOP:
            app_net_test_stop();
            return CmdResult::Handled;
        case ao_evt::SIG_NET_SET_IP: {
            auto const *ev = Q_EVT_CAST(ao_evt::EvtNetIp);

            if (svc::Net::instance().set_ip(ev->ip, ev->mask, ev->gw) != ERR_OK) {
                hal::Log::write(hal::Log::Level::Err, "net", "set ip failed");
            }
            return CmdResult::Handled;
        }
        default:
            return CmdResult::NotHandled;
    }
}

Q_STATE_DEF(NetAO, initial)
{
    (void)e;

    /* RX 桥：ISR 只投事件；本 AO 是 lwIP 唯一执行上下文 */
    (void)dev::Eth::instance().set_rx_cb(&NetAO::eth_rx_isr, nullptr);
    app::IapService::instance().init(); /* 0E：UDP 10011 监听（NetAO RTC 内） */
    tick_.armX(k_tick_ms, k_tick_ms);
    link_.armX(k_link_ms, k_link_ms);

    link_up_ = dev::Eth::instance().link_up();

    return tran(Q_STATE_CAST(link_up_ ? &NetAO::running : &NetAO::waiting_link));
}

Q_STATE_DEF(NetAO, waiting_link)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
            /* RESTARTING 期间延迟的命令在链路恢复后重新投递 */
            while (recall(&defer_q_)) {
                hal::Log::write(hal::Log::Level::Info, "net", "recall");
            }
            return Q_RET_HANDLED;
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_NET_TICK:
            tick_services();
            return Q_RET_HANDLED;
        case ao_evt::SIG_NET_LINK_POLL: {
            const pl_eth_health_t health = dev::Eth::instance().health_poll();

            dev::Eth::instance().poll_link();
            if (dev::Eth::instance().link_up()) {
                link_up_ = true;
                publish_link(true, via_selfheal_);
                via_selfheal_ = false;
                return tran(Q_STATE_CAST(&NetAO::running));
            }
            if (health != PL_ETH_HEALTH_OK) {
                hal::Log::write(hal::Log::Level::Err, "eth", "health %s", health_name(static_cast<std::uint8_t>(health)));
                publish_health(static_cast<std::uint8_t>(health), restart_count_ + 1U);
                return tran(Q_STATE_CAST(&NetAO::restarting));
            }
            return Q_RET_HANDLED;
        }
        default:
            switch (handle_common_cmd(e)) {
                case CmdResult::Restart:
                    return tran(Q_STATE_CAST(&NetAO::restarting));
                case CmdResult::Handled:
                    return Q_RET_HANDLED;
                default:
                    break;
            }
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

Q_STATE_DEF(NetAO, running)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_RX_READY:
            svc::Net::instance().poll(0U);
            return Q_RET_HANDLED;
        case ao_evt::SIG_NET_TICK:
            tick_services();
            return Q_RET_HANDLED;
        case ao_evt::SIG_NET_LINK_POLL: {
            const pl_eth_health_t health = dev::Eth::instance().health_poll();

            dev::Eth::instance().poll_link();

            if (health != PL_ETH_HEALTH_OK) {
                hal::Log::write(hal::Log::Level::Err, "eth", "health %s", health_name(static_cast<std::uint8_t>(health)));
                publish_health(static_cast<std::uint8_t>(health), restart_count_ + 1U);
                return tran(Q_STATE_CAST(&NetAO::restarting));
            }

            if (!dev::Eth::instance().link_up()) {
                if (link_up_) {
                    link_up_ = false;
                    publish_link(false, false);
                }
                return tran(Q_STATE_CAST(&NetAO::waiting_link));
            }
            return Q_RET_HANDLED;
        }
        default:
            switch (handle_common_cmd(e)) {
                case CmdResult::Restart:
                    return tran(Q_STATE_CAST(&NetAO::restarting));
                case CmdResult::Handled:
                    return Q_RET_HANDLED;
                default:
                    break;
            }
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

Q_STATE_DEF(NetAO, restarting)
{
    switch (e->sig) {
        case Q_ENTRY_SIG:
            if (link_up_) {
                link_up_ = false;
                publish_link(false, true);
            }
            restart_begun_ = false;
            begin_restart();
#if (APP_NET_QDEFER_TEST != 0U)
            {
                auto *test = ao::new_evt<QP::QEvt>(ao_evt::SIG_NET_TEST_STOP);
                if (test != nullptr) {
                    (void)ao::post(ao_evt::AoId::Net, ao_evt::AoId::Net, *this, test);
                }
            }
#endif
            return Q_RET_HANDLED;
        case Q_EXIT_SIG:
            return Q_RET_HANDLED;
        case ao_evt::SIG_NET_TCP_START:
        case ao_evt::SIG_NET_UDP_START:
        case ao_evt::SIG_NET_TCP_STOP:
        case ao_evt::SIG_NET_TEST_STOP:
        case ao_evt::SIG_NET_SET_IP:
            /* RESTARTING 期间命令延迟到链路恢复后（QDEFER/QRECALL） */
            if (defer(&defer_q_, e)) {
                hal::Log::write(hal::Log::Level::Info, "net", "defer sig %04x", (unsigned)e->sig);
            }
            else {
                hal::Log::write(hal::Log::Level::Warn, "net", "defer full sig %04x", (unsigned)e->sig);
            }
            return Q_RET_HANDLED;
        case ao_evt::SIG_NET_TICK: {
            if (!restart_begun_) {
                begin_restart();
            }

            if (restart_begun_) {
                const err_t err = dev::Eth::instance().restart_step();

                if (err == ERR_BUSY) {
                    /* 进行中 */
                }
                else if (err == ERR_OK) {
                    restart_begun_ = false;
                    restart_due_ms_ = 0U;
                    restart_backoff_ms_ = k_backoff_min_ms;
                    via_selfheal_ = true;
                    hb_ticks_++;
                    if (hb_ticks_ >= k_hb_ticks) {
                        hb_ticks_ = 0U;
                        post_heartbeat();
                    }
                    return tran(Q_STATE_CAST(&NetAO::waiting_link));
                }
                else {
                    restart_begun_ = false;
                    restart_due_ms_ = hal::Tick::ms() + restart_backoff_ms_;
                    restart_backoff_ms_ = (restart_backoff_ms_ < (k_backoff_max_ms / 2U))
                                              ? (restart_backoff_ms_ * 2U)
                                              : k_backoff_max_ms;
                }
            }

            if (++hb_ticks_ >= k_hb_ticks) {
                hb_ticks_ = 0U;
                post_heartbeat();
            }
            return Q_RET_HANDLED;
        }
        default:
            break;
    }

    return super(Q_STATE_CAST(&QP::QAsm::top));
}

} // namespace app
