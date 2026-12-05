/**
 * @file    eth_dev.cpp
 * @brief   dev::Eth 实现：板级以太网策略（M12-b：聚合 hal::EthMac/hal::EthPhy）
 *
 * MAC 优先级（docs/②架构契约/②接口契约.md §6.3）：PARAM mac 非全 0 优先
 * （dev::Param 已落地）；否则 UID 派生 mac[0]=(uid[0]&0xFC)|0x02。
 * 启动/分段重建/链路轮询语义沿用原 dev_eth 实现（M4'/M6 板上验收）。
 */

#include "eth_dev.hpp"

#include <string.h>

#include "dev_param.hpp"
#include "hal_clock_tree.hpp"
#include "hal_eth_mac.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "initcall.h"
#include "svc_net.hpp"

namespace dev
{
namespace
{

constexpr std::uint32_t k_link_poll_period_ms = 1000U;

/* 用户链路回调（set_link_cb 登记，单槽覆盖）；EthMac 回调只留一个槽，
   内部统一走 Eth::link_cb_trampoline：先驱动板级策略再转发用户回调。 */
LinkCb s_link_cb = nullptr;
void *s_link_cb_ctx = nullptr;

LinkState to_dev_link(hal::LinkState link)
{
    switch (link)
    {
    case hal::LinkState::Down:
        return LinkState::Down;
    case hal::LinkState::Up10:
        return LinkState::Up10;
    case hal::LinkState::Up100:
        return LinkState::Up100;
    default:
        return LinkState::Down;
    }
}

} // namespace

void Eth::link_cb_trampoline(hal::LinkState link, void *ctx)
{
    (void)ctx;

    Eth::instance().link_changed(to_dev_link(link));
    if (s_link_cb != nullptr)
    {
        s_link_cb(to_dev_link(link), s_link_cb_ctx);
    }
}

Eth &Eth::instance()
{
    static Eth s_inst;

    return s_inst;
}

void Eth::mac_from_uid(std::uint8_t mac[6])
{
    std::uint8_t uid[12] = {0};

    hal::ClockTree::instance().uid(uid);
    mac[0] = static_cast<std::uint8_t>((uid[0] & 0xFCU) | 0x02U); /* 组播位 0、本地管理位 1 */
    mac[1] = uid[1];
    mac[2] = uid[2];
    mac[3] = uid[3];
    mac[4] = uid[4];
    mac[5] = uid[5];
}

void Eth::link_changed(LinkState link)
{
    const bool up = (link != LinkState::Down);

    link_ = link;
    svc::Net::instance().set_link(up);

    if (up)
    {
        hal::Log::write(hal::Log::Level::Info, "eth", "link up %luM %s",
                        (unsigned long)hal::EthMac::instance().link_mbps(),
                        hal::EthMac::instance().link_full_duplex() ? "full" : "half");
    }
    else
    {
        hal::Log::write(hal::Log::Level::Warn, "eth", "link down");
    }
}

void Eth::init()
{
    /* PARAM mac 非全 0 优先，否则 UID 派生 */
    dev_param_t p = {};
    if ((dev::Param::instance().load(p) == ERR_OK) && (p.mac[0] != 0U))
    {
        (void)memcpy(mac_, p.mac, sizeof(mac_));
    }
    else
    {
        mac_from_uid(mac_);
    }

    if (hal::EthMac::instance().setup(mac_) != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "eth", "setup failed");
        return;
    }

    hal::EthMac::instance().set_link_cb(Eth::link_cb_trampoline, nullptr);
}

err_t Eth::start()
{
    err_t err = ERR_OK;

    if (started_)
    {
        return ERR_OK;
    }

    err = hal::EthMac::instance().start();
    if (err == ERR_TIMEOUT)
    {
        /* 裁决 14：3s 内未插线计入 bring-up 失败，返回 ERR_TIMEOUT 由上层
           重建路径处理；链路由 poll_link() 周期性重新发现 */
        hal::Log::write(hal::Log::Level::Warn, "eth", "link timeout at boot");
        return err;
    }
    if (err != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "eth", "start failed %d", (int)err);
        return err;
    }

    hal::Log::write(hal::Log::Level::Info, "eth", "link up at boot");

    err = svc::Net::instance().up();
    if (err != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "net", "up failed %d", (int)err);
        return err;
    }

    /* 对齐缓存状态（启动超时场景下回调可能早于 netif 创建） */
    link_changed(to_dev_link(hal::EthMac::instance().link_state()));

    started_ = true;

    return ERR_OK;
}

err_t Eth::stop()
{
    return hal::EthMac::instance().stop();
}

err_t Eth::restart()
{
    err_t err = restart_begin();

    if (err != ERR_OK)
    {
        return err;
    }

    while ((err = restart_step()) == ERR_BUSY)
    {
        hal::Tick::delay_ms(1U);
    }

    return err;
}

err_t Eth::restart_begin()
{
    err_t err = ERR_OK;

    /* 首次 setup 失败时 init 未注册回调，这里补上（幂等，覆盖注册） */
    hal::EthMac::instance().set_link_cb(Eth::link_cb_trampoline, nullptr);

    err = hal::EthMac::instance().restart_begin();
    link_ = LinkState::Down;
    svc::Net::instance().set_link(false);

    if (err != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "eth", "restart begin failed %d", (int)err);
    }

    return err;
}

err_t Eth::restart_step()
{
    err_t err = hal::EthMac::instance().restart_step();

    if (err == ERR_BUSY)
    {
        return ERR_BUSY;
    }
    if (err != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "eth", "restart step failed %d", (int)err);
        return err;
    }

    started_ = true;
    if (svc::Net::instance().up() != ERR_OK)
    { /* 启动阶段 setup 失败时 netif 还没建 */
        hal::Log::write(hal::Log::Level::Err, "net", "up failed after eth restart");
        return ERR_STATE;
    }

    hal::Log::write(hal::Log::Level::Info, "eth", "restart done, waiting link");

    return ERR_OK;
}

err_t Eth::get_mac(std::uint8_t mac[6])
{
    if (mac == nullptr)
    {
        return ERR_PARAM;
    }

    (void)memcpy(mac, mac_, sizeof(mac_));

    return ERR_OK;
}

std::uint32_t Eth::link_mbps() const
{
    return hal::EthMac::instance().link_mbps();
}

bool Eth::link_full_duplex() const
{
    return hal::EthMac::instance().link_full_duplex();
}

bool Eth::link_up() const
{
    return (link_ != LinkState::Down);
}

HealthInfo Eth::health_poll()
{
    const hal::HealthInfo h = hal::EthMac::instance().health_poll();
    HealthFault fault = HealthFault::Ok;

    switch (static_cast<hal::HealthFault>(h.fault))
    {
    case hal::HealthFault::RxStall:
        fault = HealthFault::RxStall;
        break;
    case hal::HealthFault::TxStall:
        fault = HealthFault::TxStall;
        break;
    case hal::HealthFault::Phy:
        fault = HealthFault::Phy;
        break;
    case hal::HealthFault::DmaFatal:
        fault = HealthFault::DmaFatal;
        break;
    case hal::HealthFault::Ok:
    default:
        break;
    }

    return HealthInfo{static_cast<std::uint8_t>(fault), h.count};
}

void Eth::poll_link()
{
    if (static_cast<std::uint32_t>(hal::Tick::ms() - last_poll_ms_) < k_link_poll_period_ms)
    {
        return;
    }
    last_poll_ms_ = hal::Tick::ms();

    hal::EthMac::instance().poll_link();
}

std::int32_t Eth::receive(void *buf, std::uint16_t *len)
{
    return hal::EthMac::instance().receive(buf, len);
}

err_t Eth::transmit(const void *buf, std::uint16_t len)
{
    return hal::EthMac::instance().transmit(buf, len);
}

std::uint32_t Eth::rx_pending() const
{
    return hal::EthMac::instance().rx_pending();
}

err_t Eth::set_link_cb(LinkCb cb, void *ctx)
{
    s_link_cb = cb;
    s_link_cb_ctx = ctx;
    hal::EthMac::instance().set_link_cb(Eth::link_cb_trampoline, nullptr);
    return ERR_OK;
}

err_t Eth::set_rx_cb(RxReadyCb cb, void *ctx)
{
    hal::EthMac::instance().set_rx_ready_cb(cb, ctx);
    return ERR_OK;
}

} // namespace dev

static void eth_initcall(void)
{
    dev::Eth::instance().init();
}

hw_dev_initcall(eth_initcall);
