/**
 * @file    eth_dev.cpp
 * @brief   dev::Eth 实现：板级以太网策略（M9 收尾：dev_eth 垫片逻辑并入，文件删除）
 *
 * MAC 优先级（docs/②架构契约/②接口契约.md §6.3）：PARAM mac 非全 0 优先
 * （dev::Param 已落地）；否则 UID 派生 mac[0]=(uid[0]&0xFC)|0x02。
 * 启动/分段重建/链路轮询语义沿用原 dev_eth 实现（M4'/M6 板上验收）。
 */

#include "eth_dev.hpp"

#include <stddef.h>
#include <string.h>

#include "dev_param.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "initcall.h"
#include "pl_eth.h"
#include "pl_net.h"
#include "pl_sys.h"

namespace dev {
namespace {

constexpr std::uint32_t k_link_poll_period_ms = 1000U;

} // namespace

Eth &Eth::instance()
{
    static Eth s_inst;

    return s_inst;
}

void Eth::mac_from_uid(std::uint8_t mac[6])
{
    std::uint8_t uid[12] = {0};

    pl_sys_uid(uid);
    mac[0] = static_cast<std::uint8_t>((uid[0] & 0xFCU) | 0x02U); /* 组播位 0、本地管理位 1 */
    mac[1] = uid[1];
    mac[2] = uid[2];
    mac[3] = uid[3];
    mac[4] = uid[4];
    mac[5] = uid[5];
}

void Eth::link_changed(pl_eth_link_t link)
{
    const bool up = (link != PL_ETH_LINK_DOWN);

    link_ = link;
    pl_net_set_link(up);

    if (up) {
        hal::Log::write(hal::Log::Level::Info, "eth",
               "link up %luM %s", (unsigned long)pl_eth_link_mbps(),
               pl_eth_link_full_duplex() ? "full" : "half");
    }
    else {
        hal::Log::write(hal::Log::Level::Warn, "eth", "link down");
    }
}

void Eth::init()
{
    pl_eth_cfg_t cfg = {};

    /* PARAM mac 非全 0 优先，否则 UID 派生 */
    dev_param_t p = {};
    if ((dev::Param::instance().load(p) == ERR_OK) && (p.mac[0] != 0U)) {
        (void)memcpy(mac_, p.mac, sizeof(mac_));
    }
    else {
        mac_from_uid(mac_);
    }

    (void)memcpy(cfg.mac, mac_, sizeof(mac_));

    if (pl_eth_setup(&cfg) != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "eth", "setup failed");
        return;
    }

    (void)pl_eth_set_link_cb([](pl_eth_link_t link) { Eth::instance().link_changed(link); });
}

err_t Eth::start()
{
    err_t err = ERR_OK;

    if (started_) {
        return ERR_OK;
    }

    err = pl_eth_start();
    if (err == ERR_TIMEOUT) {
        /* 裁决 14：3s 内未插线计入 bring-up 失败，返回 ERR_TIMEOUT 由上层
           重建路径处理；链路由 poll_link() 周期性重新发现 */
        hal::Log::write(hal::Log::Level::Warn, "eth", "link timeout at boot");
        return err;
    }
    if (err != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "eth", "start failed %d", (int)err);
        return err;
    }

    hal::Log::write(hal::Log::Level::Info, "eth", "link up at boot");

    err = pl_net_up();
    if (err != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "net", "up failed %d", (int)err);
        return err;
    }

    /* 对齐缓存状态（启动超时场景下回调可能早于 netif 创建） */
    link_changed(pl_eth_link_state());

    started_ = true;

    return ERR_OK;
}

err_t Eth::stop()
{
    return pl_eth_stop();
}

err_t Eth::restart()
{
    err_t err = restart_begin();

    if (err != ERR_OK) {
        return err;
    }

    while ((err = restart_step()) == ERR_BUSY) {
        hal::Tick::delay_ms(1U);
    }

    return err;
}

err_t Eth::restart_begin()
{
    err_t err = ERR_OK;

    /* 首次 setup 失败时 init 未注册回调，这里补上（幂等，覆盖注册） */
    (void)pl_eth_set_link_cb([](pl_eth_link_t link) { Eth::instance().link_changed(link); });

    err = pl_eth_restart_begin();
    link_ = PL_ETH_LINK_DOWN;
    pl_net_set_link(false);

    if (err != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "eth", "restart begin failed %d", (int)err);
    }

    return err;
}

err_t Eth::restart_step()
{
    err_t err = pl_eth_restart_step();

    if (err == ERR_BUSY) {
        return ERR_BUSY;
    }
    if (err != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "eth", "restart step failed %d", (int)err);
        return err;
    }

    started_ = true;
    if (pl_net_up() != ERR_OK) { /* 启动阶段 setup 失败时 netif 还没建 */
        hal::Log::write(hal::Log::Level::Err, "net", "up failed after eth restart");
        return ERR_STATE;
    }

    hal::Log::write(hal::Log::Level::Info, "eth", "restart done, waiting link");

    return ERR_OK;
}

err_t Eth::get_mac(std::uint8_t mac[6])
{
    if (mac == nullptr) {
        return ERR_PARAM;
    }

    (void)memcpy(mac, mac_, sizeof(mac_));

    return ERR_OK;
}

std::uint32_t Eth::link_mbps() const
{
    return pl_eth_link_mbps();
}

bool Eth::link_full_duplex() const
{
    return pl_eth_link_full_duplex();
}

bool Eth::link_up() const
{
    return (link_ != PL_ETH_LINK_DOWN);
}

pl_eth_health_t Eth::health_poll()
{
    return pl_eth_health_poll();
}

void Eth::poll_link()
{
    static std::uint32_t last = 0U;

    if (static_cast<std::uint32_t>(hal::Tick::ms() - last) < k_link_poll_period_ms) {
        return;
    }
    last = hal::Tick::ms();

    pl_eth_poll_link();
}

std::int32_t Eth::receive(void *buf, std::uint16_t *len)
{
    return pl_eth_receive(buf, len);
}

err_t Eth::transmit(const void *buf, std::uint16_t len)
{
    return pl_eth_transmit(buf, len);
}

std::uint32_t Eth::rx_pending() const
{
    return pl_eth_rx_pending();
}

err_t Eth::set_link_cb(pl_eth_link_cb_t cb)
{
    return pl_eth_set_link_cb(cb);
}

err_t Eth::set_rx_cb(pl_eth_rx_cb_t cb, void *ctx)
{
    return pl_eth_set_rx_cb(cb, ctx);
}

} // namespace dev

static void eth_initcall(void)
{
    dev::Eth::instance().init();
}

hw_dev_initcall(eth_initcall);
