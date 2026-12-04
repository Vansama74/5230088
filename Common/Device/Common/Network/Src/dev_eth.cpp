/**
 * @file    dev_eth.cpp
 * @brief   板级以太网策略：MAC 来源、启动顺序、链路状态转发与日志
 *
 * MAC 优先级（docs/②架构契约/②接口契约.md §6.3）：dev_param.mac 非全 0 优先（未落地）；
 * 否则 UID 派生 mac[0]=(uid[0]&0xFC)|0x02、mac[1..5]=uid[1..5]。
 * 详见 docs/②架构契约/②接口契约.md §6.3
 */

#include "dev_eth.h"

#include <stddef.h>
#include <string.h>

#include "initcall.h"
#include "pl_eth.h"
#include "hal_log.hpp"
#include "pl_net.h"
#include "pl_sys.h"
#include "hal_tick.hpp"

#define LINK_POLL_PERIOD_MS (1000U)

static uint8_t s_mac[6];
static pl_eth_link_t s_link = PL_ETH_LINK_DOWN;
static bool s_started = false;

static void mac_from_uid(uint8_t mac[6])
{
    uint8_t uid[12] = {0};

    pl_sys_uid(uid);
    mac[0] = (uint8_t)((uid[0] & 0xFCU) | 0x02U);  /* 组播位 0、本地管理位 1 */
    mac[1] = uid[1];
    mac[2] = uid[2];
    mac[3] = uid[3];
    mac[4] = uid[4];
    mac[5] = uid[5];
}

static void link_changed(pl_eth_link_t link)
{
    bool up = (link != PL_ETH_LINK_DOWN);

    s_link = link;
    pl_net_set_link(up);

    if (up) {
        hal::Log::write(hal::Log::Level::Info, "eth",
               "link up %luM %s", pl_eth_link_mbps(),
               pl_eth_link_full_duplex() ? "full" : "half");
    }
    else {
        hal::Log::write(hal::Log::Level::Warn, "eth", "link down");
    }
}

void dev_eth_init(void)
{
    pl_eth_cfg_t cfg;

    /* TODO(next): dev_param 落地后，若 dev_param.mac 非全 0 则优先使用 */
    mac_from_uid(s_mac);

    (void)memcpy(cfg.mac, s_mac, sizeof(s_mac));

    if (pl_eth_setup(&cfg) != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "eth", "setup failed");
        return;
    }

    (void)pl_eth_set_link_cb(link_changed);
}

err_t dev_eth_start(void)
{
    err_t err = ERR_OK;

    if (s_started) {
        return ERR_OK;
    }

    err = pl_eth_start();
    if (err == ERR_TIMEOUT) {
        /* 裁决 14：3s 内未插线计入 bring-up 失败，返回 ERR_TIMEOUT 由上层
           app_eth_rebuild() 进入 5s 非阻塞重建重试；netif 由重建路径补建，
           链路由 dev_eth_poll_link() 周期性重新发现（MAC 保持运行，插线可恢复） */
        hal::Log::write(hal::Log::Level::Warn, "eth", "link timeout at boot");
        return err;
    }
    else if (err != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "eth", "start failed %d", (int)err);
        return err;
    }
    else {
        /* 链路已建立：pl_eth_start 内部已调回调，这里只补日志 */
        hal::Log::write(hal::Log::Level::Info, "eth", "link up at boot");
    }

    err = pl_net_up();
    if (err != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "net", "up failed %d", (int)err);
        return err;
    }

    /* 对齐缓存状态（启动超时场景下回调可能早于 netif 创建） */
    link_changed(pl_eth_link_state());

    s_started = true;
    return ERR_OK;
}

err_t dev_eth_get_mac(uint8_t mac[6])
{
    if (mac == NULL) {
        return ERR_PARAM;
    }

    (void)memcpy(mac, s_mac, sizeof(s_mac));
    return ERR_OK;
}

/* 网口重建：pl_eth 负责 MAC/PHY/描述符与 DMA 重新初始化，这里同步板级缓存
   并保证 netif 先 down。分段版本供 NetAO 的 RESTARTING 状态每 10ms 推进；
   阻塞版本保留给非 AO 调用方。 */
err_t dev_eth_restart_begin(void)
{
    err_t err = ERR_OK;

    /* 首次 setup 失败时 dev_eth_init 未注册回调，这里补上（幂等，覆盖注册） */
    (void)pl_eth_set_link_cb(link_changed);

    err = pl_eth_restart_begin();
    s_link = PL_ETH_LINK_DOWN;
    pl_net_set_link(false);

    if (err != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "eth", "restart begin failed %d", (int)err);
    }

    return err;
}

err_t dev_eth_restart_step(void)
{
    err_t err = pl_eth_restart_step();

    if (err == ERR_BUSY) {
        return ERR_BUSY;
    }
    if (err != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "eth", "restart step failed %d", (int)err);
        return err;
    }

    s_started = true;
    if (pl_net_up() != ERR_OK) {        /* 启动阶段 setup 失败时 netif 还没建 */
        hal::Log::write(hal::Log::Level::Err, "net", "up failed after eth restart");
        return ERR_STATE;
    }

    hal::Log::write(hal::Log::Level::Info, "eth", "restart done, waiting link");
    return ERR_OK;
}

err_t dev_eth_restart(void)
{
    err_t err = dev_eth_restart_begin();

    if (err != ERR_OK) {
        return err;
    }

    while ((err = dev_eth_restart_step()) == ERR_BUSY) {
        hal::Tick::delay_ms(1U);
    }

    return err;
}

bool dev_eth_link_up(void)
{
    return (s_link != PL_ETH_LINK_DOWN);
}

void dev_eth_poll_link(void)
{
    static uint32_t last = 0U;

    if ((uint32_t)(hal::Tick::ms() - last) < LINK_POLL_PERIOD_MS) {
        return;
    }
    last = hal::Tick::ms();

    pl_eth_poll_link();
}

pl_eth_health_t dev_eth_health_poll(void)
{
    return pl_eth_health_poll();
}

hw_dev_initcall(dev_eth_init);
