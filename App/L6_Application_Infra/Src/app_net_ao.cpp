/**
 * @file    app_net_ao.cpp
 * @brief   NetAO 实现（M3-3/M3 遗留项补齐）；契约见 app_net_ao.hpp
 *
 * lwIP 唯一执行上下文：RX_READY/10ms tick 内批量收包、协议定时器与网络测试；
 * 1s 链路轮询与健康检查；故障或 REBUILD 请求进入 RESTARTING，由 10ms tick
 * 分段推进 MAC/PHY 重建，每步 ≤10ms，不在 RTC 内阻塞等待自协商。
 */

#include "app_net_ao.hpp"

#include "ao_events.hpp"
#include "app_diag_ao.hpp"
#include "app_iap.hpp"
#include "app_test_registry.hpp"
#include "app_supervisor_ao.hpp"
#include "eth_dev.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "svc_net.hpp"

/* QDEFER 自检：1=每次进入 RESTARTING 时自投一个无害 SIG_NET_TEST_STOP，
   验证 defer/recall 路径；正常构建保持 0。 */
#ifndef APP_NET_QDEFER_TEST
#define APP_NET_QDEFER_TEST (0U)
#endif

namespace app
{

namespace
{
constexpr std::uint32_t k_tick_ms = 10U;
constexpr std::uint32_t k_link_ms = 1000U;
constexpr std::uint32_t k_hb_ticks = 100U; /* 100 × 10ms = 1s */
constexpr std::uint32_t k_backoff_min_ms = 5000U;
constexpr std::uint32_t k_backoff_max_ms = 60000U;

QP::QEvtPtr l_defer_buf[8U];

void post_heartbeat()
{
    auto *hb = ao::new_evt<app::EvtHeartbeat>(app::SIG_HEARTBEAT);
    if (hb == nullptr)
    {
        return;
    }

    hb->src = app::AoId::Net;
    (void)ao::post(app::AoId::Net, app::AoId::Diag, DiagAO::instance(), hb);
}

const char *health_name(dev::HealthFault fault)
{
    switch (fault)
    {
    case dev::HealthFault::RxStall:
        return "rx-stall";
    case dev::HealthFault::TxStall:
        return "tx-stall";
    case dev::HealthFault::Phy:
        return "phy";
    case dev::HealthFault::DmaFatal:
        return "dma-fatal";
    default:
        return "none";
    }
}

} // namespace

NetAO::NetAO()
    : AoBase<NetAO, 32U>(Q_STATE_CAST(&NetAO::initial), app::AoId::Net), tick_(this, app::SIG_NET_TICK, 0U),
      link_(this, app::SIG_NET_LINK_POLL, 0U)
{
    defer_q_.init(l_defer_buf, 8U);
}

NetAO &NetAO::instance()
{
    static NetAO s_instance;

    return s_instance;
}

void NetAO::publish_health(dev::HealthFault fault, std::uint32_t count)
{
    auto *ev = ao::new_evt<app::EvtHealth>(app::SIG_HEALTH_FAULT);
    if (ev == nullptr)
    {
        return;
    }

    ev->fault = fault;
    ev->count = count;
    (void)ao::post(app::AoId::Net, app::AoId::Supervisor, Supervisor::instance(), ev);

    auto *diag_ev = ao::new_evt<app::EvtHealth>(app::SIG_HEALTH_FAULT);
    if (diag_ev != nullptr)
    {
        diag_ev->fault = fault;
        diag_ev->count = count;
        (void)ao::post(app::AoId::Net, app::AoId::Diag, DiagAO::instance(), diag_ev);
    }
}

void NetAO::tick_services()
{
    svc::Net::instance().poll(0U);
    app::NetTestDriver::poll();
    app::IapService::instance().poll(); /* 0E 会话：超时/延迟复位（NetAO RTC） */

    if (++hb_ticks_ >= k_hb_ticks)
    {
        hb_ticks_ = 0U;
        post_heartbeat();
    }
}

void NetAO::begin_restart()
{
    const std::uint32_t now = hal::Tick::ms();

    if (restart_begun_ || ((std::int32_t)(now - restart_due_ms_) < 0))
    {
        return;
    }

    restart_count_++;
    const err_t err = dev::Eth::instance().restart_begin();

    if (err == ERR_OK)
    {
        restart_begun_ = true;
        hal::Log::write(hal::Log::Level::Warn, "eth", "selfheal restart #%lu", (unsigned long)restart_count_);
        return;
    }

    hal::Log::write(hal::Log::Level::Err, "eth", "selfheal begin failed %d", (int)err);
    restart_due_ms_ = now + restart_backoff_ms_;
    restart_backoff_ms_ =
        (restart_backoff_ms_ < (k_backoff_max_ms / 2U)) ? (restart_backoff_ms_ * 2U) : k_backoff_max_ms;
}

NetAO::CmdResult NetAO::handle_common_cmd(const QP::QEvt *e)
{
    switch (e->sig)
    {
    case app::SIG_NET_REBUILD:
        return CmdResult::Restart;
    case app::SIG_NET_TCP_START:
        app::NetTestDriver::set_mode(app::TestKind::NetTcp);
        return CmdResult::Handled;
    case app::SIG_NET_UDP_START:
        app::NetTestDriver::set_mode(app::TestKind::NetUdp);
        return CmdResult::Handled;
    case app::SIG_NET_TCP_STOP:
    case app::SIG_NET_TEST_STOP:
        app::NetTestDriver::stop();
        return CmdResult::Handled;
    case app::SIG_NET_SET_IP:
    {
        auto const *ev = Q_EVT_CAST(app::EvtNetIp);

        if (svc::Net::instance().set_ip(ev->ip, ev->mask, ev->gw) != ERR_OK)
        {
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

    app::IapService::instance().init(); /* 0E：UDP 10011 监听（NetAO RTC 内） */
    tick_.armX(k_tick_ms, k_tick_ms);
    link_.armX(k_link_ms, k_link_ms);

    link_up_ = dev::Eth::instance().link_up();

    return tran(Q_STATE_CAST(link_up_ ? &NetAO::running : &NetAO::waiting_link));
}

Q_STATE_DEF(NetAO, waiting_link)
{
    switch (e->sig)
    {
    case Q_ENTRY_SIG:
        /* RESTARTING 期间延迟的命令在链路恢复后重新投递 */
        while (recall(&defer_q_))
        {
            hal::Log::write(hal::Log::Level::Info, "net", "recall");
        }
        return Q_RET_HANDLED;
    case Q_EXIT_SIG:
        return Q_RET_HANDLED;
    case app::SIG_LINK_UP:
        svc::Net::instance().set_link(true);
        link_up_ = true;
        return Q_RET_HANDLED;
    case app::SIG_LINK_DOWN:
        svc::Net::instance().set_link(false);
        link_up_ = false;
        return Q_RET_HANDLED;
    case app::SIG_NET_TICK:
        tick_services();
        return Q_RET_HANDLED;
    case app::SIG_NET_LINK_POLL:
    {
        const dev::HealthInfo health = dev::Eth::instance().health_poll();
        const dev::HealthFault fault = health.fault;

        dev::Eth::instance().poll_link();
        if (dev::Eth::instance().link_up())
        {
            link_up_ = true;
            return tran(Q_STATE_CAST(&NetAO::running));
        }
        if (fault != dev::HealthFault::Ok)
        {
            hal::Log::write(hal::Log::Level::Err, "eth", "health %s", health_name(fault));
            publish_health(fault, restart_count_ + 1U);
            return tran(Q_STATE_CAST(&NetAO::restarting));
        }
        return Q_RET_HANDLED;
    }
    default:
        switch (handle_common_cmd(e))
        {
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
    switch (e->sig)
    {
    case Q_ENTRY_SIG:
    case Q_EXIT_SIG:
        return Q_RET_HANDLED;
    case app::SIG_RX_READY:
        svc::Net::instance().poll(0U);
        return Q_RET_HANDLED;
    case app::SIG_LINK_UP:
        /* 链路通知 → netif 同步在 NetAO RTC 内执行（§4.1 约束⑧ 方案 a） */
        svc::Net::instance().set_link(true);
        link_up_ = true;
        return Q_RET_HANDLED;
    case app::SIG_LINK_DOWN:
        svc::Net::instance().set_link(false);
        link_up_ = false;
        return Q_RET_HANDLED;
    case app::SIG_NET_TICK:
        tick_services();
        return Q_RET_HANDLED;
    case app::SIG_NET_LINK_POLL:
    {
        const dev::HealthInfo health = dev::Eth::instance().health_poll();
        const dev::HealthFault fault = health.fault;

        dev::Eth::instance().poll_link();

        if (fault != dev::HealthFault::Ok)
        {
            hal::Log::write(hal::Log::Level::Err, "eth", "health %s", health_name(fault));
            publish_health(fault, restart_count_ + 1U);
            return tran(Q_STATE_CAST(&NetAO::restarting));
        }

        if (!dev::Eth::instance().link_up())
        {
            link_up_ = false;
            return tran(Q_STATE_CAST(&NetAO::waiting_link));
        }
        return Q_RET_HANDLED;
    }
    default:
        switch (handle_common_cmd(e))
        {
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
    switch (e->sig)
    {
    case Q_ENTRY_SIG:
        link_up_ = false; /* 链路下降事件由 app::EthBridge（EthMac restart_begin 的
                             link_cb(Down)）统一发布，本状态只维护内部状态 */
        restart_begun_ = false;
        begin_restart();
#if (APP_NET_QDEFER_TEST != 0U)
        {
            auto *test = ao::new_evt<QP::QEvt>(app::SIG_NET_TEST_STOP);
            if (test != nullptr)
            {
                (void)ao::post(app::AoId::Net, app::AoId::Net, *this, test);
            }
        }
#endif
        return Q_RET_HANDLED;
    case Q_EXIT_SIG:
        return Q_RET_HANDLED;
    case app::SIG_NET_TCP_START:
    case app::SIG_NET_UDP_START:
    case app::SIG_NET_TCP_STOP:
    case app::SIG_NET_TEST_STOP:
    case app::SIG_NET_SET_IP:
        /* RESTARTING 期间命令延迟到链路恢复后（QDEFER/QRECALL） */
        if (defer(&defer_q_, e))
        {
            hal::Log::write(hal::Log::Level::Info, "net", "defer sig %04x", (unsigned)e->sig);
        }
        else
        {
            hal::Log::write(hal::Log::Level::Warn, "net", "defer full sig %04x", (unsigned)e->sig);
        }
        return Q_RET_HANDLED;
    case app::SIG_NET_TICK:
    {
        if (!restart_begun_)
        {
            begin_restart();
        }

        if (restart_begun_)
        {
            const err_t err = dev::Eth::instance().restart_step();

            if (err == ERR_BUSY)
            {
                /* 进行中 */
            }
            else if (err == ERR_OK)
            {
                restart_begun_ = false;
                restart_due_ms_ = 0U;
                restart_backoff_ms_ = k_backoff_min_ms;
                /* netif 创建/重建由 L6 在 NetAO RTC 内编排（§4.1 约束⑧）；幂等 */
                (void)svc::Net::instance().up();
                hb_ticks_++;
                if (hb_ticks_ >= k_hb_ticks)
                {
                    hb_ticks_ = 0U;
                    post_heartbeat();
                }
                return tran(Q_STATE_CAST(&NetAO::waiting_link));
            }
            else
            {
                restart_begun_ = false;
                restart_due_ms_ = hal::Tick::ms() + restart_backoff_ms_;
                restart_backoff_ms_ =
                    (restart_backoff_ms_ < (k_backoff_max_ms / 2U)) ? (restart_backoff_ms_ * 2U) : k_backoff_max_ms;
            }
        }

        if (++hb_ticks_ >= k_hb_ticks)
        {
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
