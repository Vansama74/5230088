/**
 * @file    dev_eth.cpp
 * @brief   板级以太网策略：MAC 来源、启动顺序、链路状态转发与日志
 *
 * MAC 优先级（docs/02 §6.3）：dev_param.mac 非全 0 优先（未落地）；
 * 否则 UID 派生 mac[0]=(uid[0]&0xFC)|0x02、mac[1..5]=uid[1..5]。
 * 详见 docs/02_HAL_BSP接口设计.md §6.3
 */

#include "dev_eth.h"

#include <stddef.h>
#include <string.h>

#include "initcall.h"
#include "pl_eth.h"
#include "pl_log.h"
#include "pl_net.h"
#include "pl_sys.h"
#include "pl_tick.h"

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
        pl_log(PL_LOG_INFO, "eth",
               "link up %luM %s", pl_eth_link_mbps(),
               pl_eth_link_full_duplex() ? "full" : "half");
    }
    else {
        pl_log(PL_LOG_WARN, "eth", "link down");
    }
}

void dev_eth_init(void)
{
    pl_eth_cfg_t cfg;

    /* TODO(next): dev_param 落地后，若 dev_param.mac 非全 0 则优先使用 */
    mac_from_uid(s_mac);

    (void)memcpy(cfg.mac, s_mac, sizeof(s_mac));

    if (pl_eth_setup(&cfg) != ERR_OK) {
        pl_log(PL_LOG_ERR, "eth", "setup failed");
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
        pl_log(PL_LOG_WARN, "eth", "link timeout at boot");
        return err;
    }
    else if (err != ERR_OK) {
        pl_log(PL_LOG_ERR, "eth", "start failed %d", (int)err);
        return err;
    }
    else {
        /* 链路已建立：pl_eth_start 内部已调回调，这里只补日志 */
        pl_log(PL_LOG_INFO, "eth", "link up at boot");
    }

    err = pl_net_up();
    if (err != ERR_OK) {
        pl_log(PL_LOG_ERR, "net", "up failed %d", (int)err);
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

/* HSE 恢复后的网口重建：pl_eth 负责 MAC/PHY/描述符与 DMA 重新初始化，
   这里同步板级缓存并保证 netif 先 down（pl_eth_restart 内的链路回调已置 down，
   重复调用是幂等的）。链路重新建立由 dev_eth_poll_link() 的 1s 轮询发现。 */
err_t dev_eth_restart(void)
{
    err_t err = ERR_OK;

    /* 首次 setup 失败时 dev_eth_init 未注册回调，这里补上（幂等，覆盖注册） */
    (void)pl_eth_set_link_cb(link_changed);

    err = pl_eth_restart();
    s_link = PL_ETH_LINK_DOWN;
    pl_net_set_link(false);

    if (err != ERR_OK) {
        pl_log(PL_LOG_ERR, "eth", "restart failed %d", (int)err);
        return err;
    }

    s_started = true;
    if (pl_net_up() != ERR_OK) {        /* 启动阶段 setup 失败时 netif 还没建 */
        pl_log(PL_LOG_ERR, "net", "up failed after eth restart");
        return ERR_STATE;
    }

    pl_log(PL_LOG_INFO, "eth", "restart done, waiting link");

    return ERR_OK;
}

bool dev_eth_link_up(void)
{
    return (s_link != PL_ETH_LINK_DOWN);
}

#define SELFHEAL_BACKOFF_MIN_MS (5000U)
#define SELFHEAL_BACKOFF_MAX_MS (60000U)

static uint32_t s_selfheal_backoff_ms = SELFHEAL_BACKOFF_MIN_MS;
static uint32_t s_selfheal_due_ms = 0U;
static uint32_t s_selfheal_count = 0U;

static const char *selfheal_name(pl_eth_health_t health)
{
    switch (health) {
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

/* 网络底层损坏的热自愈：热重启 MAC/PHY/描述符并让 netif 先 down 再随链路 up，
   不重启系统；5s 起步、每次翻倍、上限 60s，避免损坏持续时形成重启风暴。 */
static void dev_eth_selfheal(pl_eth_health_t health)
{
    uint32_t now = pl_tick_ms();
    err_t err = ERR_OK;

    if ((int32_t)(now - s_selfheal_due_ms) < 0) {
        return;
    }

    s_selfheal_count++;
    pl_log(PL_LOG_ERR, "eth", "selfheal %s #%lu", selfheal_name(health),
           (unsigned long)s_selfheal_count);

    err = dev_eth_restart();
    s_selfheal_due_ms = now + s_selfheal_backoff_ms;
    s_selfheal_backoff_ms = (s_selfheal_backoff_ms < (SELFHEAL_BACKOFF_MAX_MS / 2U))
                                ? (s_selfheal_backoff_ms * 2U)
                                : SELFHEAL_BACKOFF_MAX_MS;

    if (err != ERR_OK) {
        pl_log(PL_LOG_ERR, "eth", "selfheal restart failed %d", (int)err);
    }
}

void dev_eth_poll_link(void)
{
    static uint32_t last = 0U;
    pl_eth_health_t health = PL_ETH_HEALTH_OK;

    if ((uint32_t)(pl_tick_ms() - last) < LINK_POLL_PERIOD_MS) {
        return;
    }
    last = pl_tick_ms();

    pl_eth_poll_link();

    health = pl_eth_health_poll();
    if (health != PL_ETH_HEALTH_OK) {
        dev_eth_selfheal(health);
    }
}

hw_dev_initcall(dev_eth_init);
