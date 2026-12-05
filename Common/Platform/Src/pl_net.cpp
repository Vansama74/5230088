/**
 * @file    pl_net.cpp
 * @brief   LwIP 适配层薄壳：init/up/poll/IP 配置；不含任何 LwIP 头文件
 *
 * 唯一允许包含 lwip 头文件的文件是 pl_net_adapt.c（docs/②架构契约/②接口契约.md §6.2）；
 * 本文件只做状态机与转发。
 * 详见 docs/②架构契约/②接口契约.md §6.2
 */

#include "pl_net.h"

#include <stddef.h>

#include "board_config.h"
#include "initcall.h"
#include "pl_eth.h"
#include "pl_net_internal.h"

static const uint8_t s_default_ip[4] = {BOARD_ETH_IP_ADDR0, BOARD_ETH_IP_ADDR1,
                                        BOARD_ETH_IP_ADDR2, BOARD_ETH_IP_ADDR3};
static const uint8_t s_default_mask[4] = {BOARD_ETH_MASK0, BOARD_ETH_MASK1,
                                          BOARD_ETH_MASK2, BOARD_ETH_MASK3};
static const uint8_t s_default_gw[4] = {BOARD_ETH_GW0, BOARD_ETH_GW1,
                                        BOARD_ETH_GW2, BOARD_ETH_GW3};

void pl_net_init(void)
{
    /* initcall 占位：netif 创建由 pl_net_up() 完成（需要 dev_eth 先给出 MAC） */
}

err_t pl_net_up(void)
{
    uint8_t mac[6] = {0};

    /* MAC 由 dev::Eth::init() 在 hw_dev 层写入 pl_eth；这里取回并交给 netif */
    if (pl_eth_get_mac(mac) != ERR_OK) {
        return ERR_STATE;
    }

    return (err_t)pl_net_adapt_create(mac, s_default_ip, s_default_mask, s_default_gw);
}

err_t pl_net_down(void)
{
    pl_net_adapt_set_link(false);
    return ERR_OK;
}

void pl_net_poll(void)
{
    uint32_t budget = PL_ETH_RX_DESC_COUNT;

    /* 批量取帧（docs/②架构契约/②接口契约.md §6.2）：把 DMA 环里已完成的帧在同一轮取完，上限一圈环深。
       1ms 轮询节拍下每轮只取 1 帧会把接收锁在 1000 帧/s，TCP 发送又被
       「每轮 1 个 ACK」锁在 1 MSS/ms（2026-11-09 实测瓶颈）；批量后一轮最多
       PL_ETH_RX_DESC_COUNT 帧，仍保证 compat_task 的喂狗/LED/日志不被饿死。 */
    while ((budget > 0U) && pl_net_adapt_input()) {
        budget--;
    }

    pl_net_adapt_periodic();
}

err_t pl_net_set_ip(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4])
{
    if ((ip == NULL) || (mask == NULL) || (gw == NULL)) {
        return ERR_PARAM;
    }

    return (err_t)pl_net_adapt_set_ip(ip, mask, gw);
}

err_t pl_net_get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4])
{
    if ((ip == NULL) || (mask == NULL) || (gw == NULL)) {
        return ERR_PARAM;
    }

    return (err_t)pl_net_adapt_get_ip(ip, mask, gw);
}

bool pl_net_link_up(void)
{
    return pl_net_adapt_link_up();
}

void pl_net_set_link(bool up)
{
    pl_net_adapt_set_link(up);
}

hw_post_initcall(pl_net_init);

bool pl_net_udp_listen(uint16_t port, pl_net_udp_rx_cb_t cb, void *ctx)
{
    return pl_net_adapt_udp_listen(port, (pl_net_adapt_udp_cb_t)cb, ctx);
}

void pl_net_udp_close(void)
{
    pl_net_adapt_udp_close();
}

err_t pl_net_udp_sendto(const uint8_t dst[4], uint16_t port, const void *buf, uint16_t len)
{
    const int32_t r = pl_net_adapt_udp_sendto(dst, port, buf, len);

    return (r == 0) ? ERR_OK : (err_t)r;
}
