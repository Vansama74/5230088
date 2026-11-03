/**
 * @file    pl_net_adapt.c
 * @brief   LwIP 与 pl_eth 的唯一边界：ethernetif_init / low_level_output / sys_now
 *
 * 全工程唯一包含 lwip 头文件的文件；数据流见 docs/02_HAL_BSP接口设计.md §6.2。
 * 本文件同时使用 LwIP err_t 与工程 err_code.h 会冲突，故不包含 pl_eth.h——
 * 对 pl_eth/pl_tick 只做前置声明，返回值一律 int32_t（取值与工程 err_t 相同）。
 */

#include "pl_net_internal.h"

#include <stddef.h>
#include <string.h>

#include "lwip/etharp.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/timeouts.h"
#include "netif/ethernet.h"

/* ---- 前置声明（不包含 pl_eth.h/pl_tick.h，避免 err_t 冲突） ---- */
int32_t  pl_eth_receive(void *buf, uint16_t *len);
int32_t  pl_eth_transmit(const void *buf, uint16_t len);
uint32_t pl_tick_ms(void);

/* ---- LwIP 回调签名（netif_init_fn / netif_linkoutput_fn 用 lwip err_t） ---- */
static err_t low_level_output(struct netif *netif, struct pbuf *p);
static err_t ethernetif_init(struct netif *netif);
uint32_t sys_now(void);

static struct netif s_netif;
static uint8_t s_frame_buf[PL_NET_FRAME_BUF_SIZE];
static bool s_created = false;
static bool s_link_up = false;

/** @brief LwIP 时基：毫秒。 */
uint32_t sys_now(void)
{
    return pl_tick_ms();
}

/**
 * @brief 发送一帧（netif->linkoutput 实现）。
 * @return ERR_OK；无空闲描述符/无链路返回 ERR_IF（上层按接口错误处理）。
 */
static err_t low_level_output(struct netif *netif, struct pbuf *p)
{
    uint16_t len = 0U;
    uint16_t offset = 0U;
    uint16_t chunk = 0U;
    const struct pbuf *q = p;

    (void)netif;

    if (p->tot_len > PL_NET_FRAME_BUF_SIZE) {
        return ERR_IF;
    }

    /* 串接 pbuf 链到整帧缓冲（rv32imac 无 dcache，拷贝后可直接提交） */
    while (q != NULL) {
        chunk = (uint16_t)q->len;
        (void)memcpy(&s_frame_buf[offset], q->payload, (size_t)chunk);
        offset = (uint16_t)(offset + chunk);
        q = q->next;
    }
    len = offset;

    if (pl_eth_transmit(s_frame_buf, len) != 0) {
        return ERR_IF;      /* 无空闲描述符/无链路：按接口错误让 LwIP 决定重试/丢帧 */
    }
    return ERR_OK;
}

/**
 * @brief netif 初始化回调：挂 MAC 与 linkoutput。
 */
static err_t ethernetif_init(struct netif *netif)
{
    netif->name[0] = 'e';
    netif->name[1] = '0';
    netif->output = etharp_output;
    netif->linkoutput = low_level_output;
    netif->mtu = 1500U;
    /* LINK_UP 由 pl_net_adapt_create/set_link 按实际链路状态维护，初始不置 */
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP;

    return ERR_OK;
}

int32_t pl_net_adapt_create(const uint8_t mac[6], const uint8_t ip[4],
                            const uint8_t mask[4], const uint8_t gw[4])
{
    ip4_addr_t ipaddr = {0};
    ip4_addr_t netmask = {0};
    ip4_addr_t gwaddr = {0};

    if (s_created) {
        return 0;   /* ERR_OK：幂等，不重复创建（也避免重置运行期改过的 IP） */
    }

    lwip_init();

    IP4_ADDR(&ipaddr, ip[0], ip[1], ip[2], ip[3]);
    IP4_ADDR(&netmask, mask[0], mask[1], mask[2], mask[3]);
    IP4_ADDR(&gwaddr, gw[0], gw[1], gw[2], gw[3]);

    /* input 必须传 ethernet_input（按以太网类型分流 ARP/IPv4）不得传 NULL：
       NO_SYS=1 下 netif_add 会把 input 原样写入 netif->input，NULL 会导致收包时
       空指针跳转复位。FreeRTOS 落地（NO_SYS=0）后改为 tcpip_input。 */
    if (netif_add(&s_netif, &ipaddr, &netmask, &gwaddr, NULL, ethernetif_init,
                  ethernet_input) == NULL) {
        return -5;  /* ERR_NOMEM */
    }
    netif_set_default(&s_netif);
    netif_set_up(&s_netif);

    /* 回填 netif 的 MAC（dev_eth 提供的地址） */
    (void)memcpy((uint8_t *)s_netif.hwaddr, mac, 6U);
    s_netif.hwaddr_len = 6U;

    /* 应用创建前可能已到达的链路状态 */
    if (s_link_up) {
        netif_set_link_up(&s_netif);
    }
    else {
        netif_set_link_down(&s_netif);
    }

    s_created = true;
    return 0;
}

/**
 * @brief 收包：一次一帧，交给 netif->input；ISR 不进入本函数。
 */
void pl_net_adapt_input(void)
{
    int32_t n = 0;
    uint16_t len = 0U;
    struct pbuf *p = NULL;

    n = pl_eth_receive(s_frame_buf, &len);
    if (n <= 0) {
        return;
    }

    p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
    if (p == NULL) {
        return;     /* 内存不足丢帧，上层重传 */
    }

    if (pbuf_take(p, s_frame_buf, (u16_t)len) != ERR_OK) {
        pbuf_free(p);
        return;
    }

    if (s_netif.input(p, &s_netif) != ERR_OK) {
        pbuf_free(p);
    }
}

/** @brief LwIP 定时器（ARP/ICMP 重传等），主循环每轮调用。 */
void pl_net_adapt_periodic(void)
{
    sys_check_timeouts();
}

int32_t pl_net_adapt_set_ip(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4])
{
    ip4_addr_t ipaddr = {0};
    ip4_addr_t netmask = {0};
    ip4_addr_t gwaddr = {0};

    if (!s_created) {
        return -9;  /* ERR_STATE */
    }

    IP4_ADDR(&ipaddr, ip[0], ip[1], ip[2], ip[3]);
    IP4_ADDR(&netmask, mask[0], mask[1], mask[2], mask[3]);
    IP4_ADDR(&gwaddr, gw[0], gw[1], gw[2], gw[3]);
    netif_set_addr(&s_netif, &ipaddr, &netmask, &gwaddr);

    return 0;
}

int32_t pl_net_adapt_get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4])
{
    if (!s_created) {
        return -9;  /* ERR_STATE */
    }

    ip[0] = (uint8_t)(ip4_addr_get_u32(ip_2_ip4(&s_netif.ip_addr)) & 0xFFU);
    ip[1] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&s_netif.ip_addr)) >> 8) & 0xFFU);
    ip[2] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&s_netif.ip_addr)) >> 16) & 0xFFU);
    ip[3] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&s_netif.ip_addr)) >> 24) & 0xFFU);
    mask[0] = (uint8_t)(ip4_addr_get_u32(ip_2_ip4(&s_netif.netmask)) & 0xFFU);
    mask[1] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&s_netif.netmask)) >> 8) & 0xFFU);
    mask[2] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&s_netif.netmask)) >> 16) & 0xFFU);
    mask[3] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&s_netif.netmask)) >> 24) & 0xFFU);
    gw[0] = (uint8_t)(ip4_addr_get_u32(ip_2_ip4(&s_netif.gw)) & 0xFFU);
    gw[1] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&s_netif.gw)) >> 8) & 0xFFU);
    gw[2] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&s_netif.gw)) >> 16) & 0xFFU);
    gw[3] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&s_netif.gw)) >> 24) & 0xFFU);

    return 0;
}

void pl_net_adapt_set_link(bool up)
{
    s_link_up = up;
    if (!s_created) {
        return;
    }

    if (up) {
        netif_set_link_up(&s_netif);
    }
    else {
        netif_set_link_down(&s_netif);
    }
}

bool pl_net_adapt_link_up(void)
{
    return (s_created && ((s_netif.flags & NETIF_FLAG_LINK_UP) != 0U));
}
