/**
 * @file    svc_net_lwip.cpp
 * @brief   LwIP 与 hal::EthMac 的唯一边界：ethernetif_init / low_level_output / sys_now
 *
 * 全工程唯一包含 lwip 头文件的编译单元；数据流见 docs/②架构契约/②接口契约.md §4.1。
 * 本文件同时使用 LwIP err_t 与工程 err_code.h 会冲突，故不包含 hal_eth_mac.h
 * ——对 EthMac/时基只做 C 桥前置声明，返回值一律 int32_t（取值与工程 err_t 相同）。
 * M13 ① 类壳收归：netif/帧缓冲/链路/UDP 状态收归本 TU 内 NetLwipImpl 实例成员，
 * lwIP C 回调保持 C 边界经静态成员转发；ISR 锁存豁免清单：无（全状态仅
 * 任务/poll 上下文，NO_SYS=1）。
 */

#include "svc_net_internal.h"

#include <stddef.h>
#include <string.h>

#include "hal_log.hpp"
#include "lwip/etharp.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/timeouts.h"
#include "lwip/udp.h"
#include "netif/ethernet.h"

/* ---- C 桥前置声明（不包含 hal_eth_mac.h/hal_tick.h，避免 err_t 冲突）。
       C++ 实现必须显式 extern "C"：全部跨 C/C++ 边界（lwIP 是 C） ---- */
extern "C"
{
    std::int32_t eth_mac_receive_c(void *buf, std::uint16_t *len);
    std::int32_t eth_mac_transmit_c(const void *buf, std::uint16_t len);
    std::uint32_t eth_mac_rx_pending_c(void);
    std::uint32_t sys_now(void);
    std::uint32_t hal_tick_ms_c(void);
}

/* 收包直接写 pbuf 池缓冲：池缓冲必须容得下一整帧，否则 pbuf_alloc 会返回链式 pbuf，
   receive 写 p->payload 就会越界。App/Recovery 的 lwipopts 都必须是 1536。
   帧尺寸对偶（契约 §2.9 约束⑦）：svc_net.cpp 另断 SVCNET_FRAME_BUF_SIZE ==
   hal::EthMac::k_frame_buf_size——链式成立，任一侧改动编译期拦截。 */
static_assert(PBUF_POOL_BUFSIZE >= SVCNET_FRAME_BUF_SIZE,
              "PBUF_POOL_BUFSIZE must be >= SVCNET_FRAME_BUF_SIZE (zero-copy RX into pbuf pool)");

namespace
{

/** @brief lwIP TU 内部 impl：netif/整帧缓冲/链路/UDP 状态收归实例成员（M13 ①）。 */
class NetLwipImpl final
{
  public:
    static NetLwipImpl &instance()
    {
        static NetLwipImpl s_impl;
        return s_impl;
    }

    /* LwIP 回调（netif_init_fn / netif_linkoutput_fn / udp_recv_fn 签名，lwip err_t） */
    static err_t low_level_output(struct netif *netif, struct pbuf *p);
    static err_t ethernetif_init(struct netif *netif);
    static void udp_recv_cb(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port);

    int32_t create(const uint8_t mac[6], const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]);
    bool input(void);
    int32_t set_ip(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4]);
    int32_t get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4]);
    void set_link(bool up);
    bool link_up(void);
    bool udp_listen(uint16_t port, svc_net_udp_cb_t cb, void *ctx);
    void udp_close(void);
    int32_t udp_sendto(const uint8_t dst[4], uint16_t port, const void *buf, uint16_t len);

  private:
    NetLwipImpl() = default;

    void rx_drop_note(void);

    struct netif netif_{};
    uint8_t frame_buf_[SVCNET_FRAME_BUF_SIZE]{};
    bool created_ = false;
    bool link_up_ = false;
    uint32_t rx_drop_ = 0U;
    struct udp_pcb *udp_pcb_ = nullptr;
    svc_net_udp_cb_t udp_cb_ = nullptr;
    void *udp_ctx_ = nullptr;
    uint8_t udp_buf_[SVCNET_FRAME_BUF_SIZE]{};
};

/**
 * @brief 发送一帧（netif->linkoutput 实现）。
 * @return ERR_OK；无空闲描述符/无链路返回 ERR_IF（上层按接口错误处理）。
 * @note  单 pbuf 走零拷贝直通（省一次整帧拷贝）；链式 pbuf 才拼到整帧缓冲。
 */
err_t NetLwipImpl::low_level_output(struct netif *netif, struct pbuf *p)
{
    uint16_t len = 0U;
    uint16_t offset = 0U;
    uint16_t chunk = 0U;
    const struct pbuf *q = p;
    NetLwipImpl &impl = instance();

    (void)netif;

    if (p->tot_len > SVCNET_FRAME_BUF_SIZE)
    {
        return ERR_IF;
    }

    /* 常见路径（TCP/UDP 头与载荷同块，lwIP 默认 TCP_OVERSIZE）：直接提交 */
    if (p->next == NULL)
    {
        if (eth_mac_transmit_c(p->payload, (uint16_t)p->tot_len) != 0)
        {
            return ERR_IF;
        }
        return ERR_OK;
    }

    /* 串接 pbuf 链到整帧缓冲（rv32imac 无 dcache，拷贝后可直接提交） */
    while (q != NULL)
    {
        chunk = (uint16_t)q->len;
        (void)memcpy(&impl.frame_buf_[offset], q->payload, (size_t)chunk);
        offset = (uint16_t)(offset + chunk);
        q = q->next;
    }
    len = offset;

    if (eth_mac_transmit_c(impl.frame_buf_, len) != 0)
    {
        return ERR_IF; /* 无空闲描述符/无链路：按接口错误让 LwIP 决定重试/丢帧 */
    }
    return ERR_OK;
}

/**
 * @brief netif 初始化回调：挂 MAC 与 linkoutput。
 */
err_t NetLwipImpl::ethernetif_init(struct netif *netif)
{
    netif->name[0] = 'e';
    netif->name[1] = '0';
    netif->output = etharp_output;
    netif->linkoutput = &NetLwipImpl::low_level_output;
    netif->mtu = 1500U;
    /* LINK_UP 由 create/set_link 按实际链路状态维护，初始不置 */
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP;

    return ERR_OK;
}

/** @brief RX 丢帧计数（pbuf 池不足 / 交付失败）；按 1、512、1024… 抽样打日志。 */
void NetLwipImpl::rx_drop_note()
{
    rx_drop_++;
    if ((rx_drop_ == 1U) || ((rx_drop_ % 512U) == 0U))
    {
        hal::Log::write(hal::Log::Level::Warn, "net", "rx drop %lu (pbuf pool/input)", (unsigned long)rx_drop_);
    }
}

int32_t NetLwipImpl::create(const uint8_t mac[6], const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4])
{
    ip4_addr_t ipaddr = {0};
    ip4_addr_t netmask = {0};
    ip4_addr_t gwaddr = {0};

    if (created_)
    {
        return 0; /* ERR_OK：幂等，不重复创建（也避免重置运行期改过的 IP） */
    }

    lwip_init();

    IP4_ADDR(&ipaddr, ip[0], ip[1], ip[2], ip[3]);
    IP4_ADDR(&netmask, mask[0], mask[1], mask[2], mask[3]);
    IP4_ADDR(&gwaddr, gw[0], gw[1], gw[2], gw[3]);

    /* input 必须传 ethernet_input（按以太网类型分流 ARP/IPv4）不得传 NULL：
       NO_SYS=1 下 netif_add 会把 input 原样写入 netif->input，NULL 会导致收包时
       空指针跳转复位。NO_SYS=1 下保持 ethernet_input（QK 单栈内核沿用）。 */
    if (netif_add(&netif_, &ipaddr, &netmask, &gwaddr, NULL, &NetLwipImpl::ethernetif_init, ethernet_input) == NULL)
    {
        return SVCNET_ERR_NOMEM;
    }
    netif_set_default(&netif_);
    netif_set_up(&netif_);

    /* 回填 netif 的 MAC（dev_eth 提供的地址） */
    (void)memcpy((uint8_t *)netif_.hwaddr, mac, 6U);
    netif_.hwaddr_len = 6U;

    /* 应用创建前可能已到达的链路状态 */
    if (link_up_)
    {
        netif_set_link_up(&netif_);
    }
    else
    {
        netif_set_link_down(&netif_);
    }

    created_ = true;
    return 0;
}

/**
 * @brief 批量收包的一步：取一帧直接收进 pbuf 池并交给 netif->input。
 * @return true = RX 环前进了一格（收到/错误帧归还/交付失败），可继续批量；
 *         false = 环里没有完成帧或 MAC 未 setup，本轮批量结束。
 * @note  收包目标就是 pbuf 池缓冲，省掉「整帧缓冲 + pbuf_take」的第二次拷贝。
 *        pbuf 池不足时把帧取走丢弃（不占着描述符堵死后续重传），并累加丢帧计数。
 */
bool NetLwipImpl::input()
{
    int32_t n = 0;
    uint16_t len = 0U;
    struct pbuf *p = NULL;

    if (eth_mac_rx_pending_c() == 0U)
    {
        return false;
    }

    p = pbuf_alloc(PBUF_RAW, (u16_t)SVCNET_FRAME_BUF_SIZE, PBUF_POOL);
    if (p == NULL)
    {
        n = eth_mac_receive_c(frame_buf_, &len); /* 池空：取走并丢弃，归还描述符 */
        rx_drop_note();
        return (n > 0) || (n == SVCNET_ERR_IO);
    }

    n = eth_mac_receive_c(p->payload, &len);
    if (n <= 0)
    {
        pbuf_free(p);
        return (n == SVCNET_ERR_IO); /* 错误帧已归还描述符：批量继续 */
    }

    pbuf_realloc(p, (u16_t)len);
    if (netif_.input(p, &netif_) != ERR_OK)
    {
        pbuf_free(p);
        rx_drop_note();
    }

    return true;
}

int32_t NetLwipImpl::set_ip(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4])
{
    ip4_addr_t ipaddr = {0};
    ip4_addr_t netmask = {0};
    ip4_addr_t gwaddr = {0};

    if (!created_)
    {
        return SVCNET_ERR_STATE;
    }

    IP4_ADDR(&ipaddr, ip[0], ip[1], ip[2], ip[3]);
    IP4_ADDR(&netmask, mask[0], mask[1], mask[2], mask[3]);
    IP4_ADDR(&gwaddr, gw[0], gw[1], gw[2], gw[3]);
    netif_set_addr(&netif_, &ipaddr, &netmask, &gwaddr);

    return 0;
}

int32_t NetLwipImpl::get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4])
{
    if (!created_)
    {
        return SVCNET_ERR_STATE;
    }

    ip[0] = (uint8_t)(ip4_addr_get_u32(ip_2_ip4(&netif_.ip_addr)) & 0xFFU);
    ip[1] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&netif_.ip_addr)) >> 8) & 0xFFU);
    ip[2] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&netif_.ip_addr)) >> 16) & 0xFFU);
    ip[3] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&netif_.ip_addr)) >> 24) & 0xFFU);
    mask[0] = (uint8_t)(ip4_addr_get_u32(ip_2_ip4(&netif_.netmask)) & 0xFFU);
    mask[1] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&netif_.netmask)) >> 8) & 0xFFU);
    mask[2] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&netif_.netmask)) >> 16) & 0xFFU);
    mask[3] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&netif_.netmask)) >> 24) & 0xFFU);
    gw[0] = (uint8_t)(ip4_addr_get_u32(ip_2_ip4(&netif_.gw)) & 0xFFU);
    gw[1] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&netif_.gw)) >> 8) & 0xFFU);
    gw[2] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&netif_.gw)) >> 16) & 0xFFU);
    gw[3] = (uint8_t)((ip4_addr_get_u32(ip_2_ip4(&netif_.gw)) >> 24) & 0xFFU);

    return 0;
}

void NetLwipImpl::set_link(bool up)
{
    link_up_ = up;
    if (!created_)
    {
        return;
    }

    if (up)
    {
        netif_set_link_up(&netif_);
    }
    else
    {
        netif_set_link_down(&netif_);
    }
}

bool NetLwipImpl::link_up()
{
    return (created_ && ((netif_.flags & NETIF_FLAG_LINK_UP) != 0U));
}

/* UDP：0E IAP 通道（docs/②架构契约/④远程升级协议.md §2.2）。NO_SYS=1 下 recv 回调运行在 poll
   上下文；单帧 ≤1044B，缓冲 1536B 足够。 */

void NetLwipImpl::udp_recv_cb(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    NetLwipImpl &impl = instance();

    (void)arg;
    (void)pcb;

    if ((impl.udp_cb_ == NULL) || (p == NULL))
    {
        if (p != NULL)
        {
            pbuf_free(p);
        }
        return;
    }

    uint8_t src[4] = {0U, 0U, 0U, 0U};
    if (addr != NULL)
    {
        const uint32_t ipw = ip4_addr_get_u32(ip_2_ip4(addr));

        src[0] = (uint8_t)(ipw & 0xFFU);
        src[1] = (uint8_t)((ipw >> 8) & 0xFFU);
        src[2] = (uint8_t)((ipw >> 16) & 0xFFU);
        src[3] = (uint8_t)((ipw >> 24) & 0xFFU);
    }
    const uint16_t len = (uint16_t)pbuf_copy_partial(p, impl.udp_buf_, sizeof(impl.udp_buf_), 0U);

    pbuf_free(p);
    impl.udp_cb_(impl.udp_ctx_, src, port, impl.udp_buf_, len);
}

bool NetLwipImpl::udp_listen(uint16_t port, svc_net_udp_cb_t cb, void *ctx)
{
    udp_close();

    struct udp_pcb *pcb = udp_new();
    if (pcb == NULL)
    {
        return false;
    }
    if (udp_bind(pcb, IP_ADDR_ANY, port) != ERR_OK)
    {
        udp_remove(pcb);
        return false;
    }

    udp_pcb_ = pcb;
    udp_cb_ = cb;
    udp_ctx_ = ctx;
    udp_recv(pcb, &NetLwipImpl::udp_recv_cb, NULL);
    return true;
}

void NetLwipImpl::udp_close()
{
    if (udp_pcb_ != NULL)
    {
        udp_remove(udp_pcb_);
        udp_pcb_ = NULL;
    }
    udp_cb_ = NULL;
    udp_ctx_ = NULL;
}

int32_t NetLwipImpl::udp_sendto(const uint8_t dst[4], uint16_t port, const void *buf, uint16_t len)
{
    if ((udp_pcb_ == NULL) || (buf == NULL) || (len == 0U))
    {
        return SVCNET_ERR_STATE;
    }

    struct pbuf *p = pbuf_alloc(PBUF_TRANSPORT, len, PBUF_RAM);
    if (p == NULL)
    {
        return SVCNET_ERR_NOMEM;
    }
    if (pbuf_take(p, buf, len) != ERR_OK)
    {
        pbuf_free(p);
        return SVCNET_ERR_IO;
    }

    ip4_addr_t a;
    IP4_ADDR(&a, dst[0], dst[1], dst[2], dst[3]);
    /* :: 限定调用 lwIP 全局函数（本类成员同名，未限定会遮蔽成递归） */
    const err_t e = ::udp_sendto(udp_pcb_, p, &a, port);

    pbuf_free(p);
    return (e == ERR_OK) ? 0 : SVCNET_ERR_IO;
}

} // namespace

/** @brief LwIP 时基：毫秒。 */
extern "C" uint32_t sys_now(void)
{
    return hal_tick_ms_c();
}

int32_t svc_net_lwip_create(const uint8_t mac[6], const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4])
{
    return NetLwipImpl::instance().create(mac, ip, mask, gw);
}

bool svc_net_lwip_input(void)
{
    return NetLwipImpl::instance().input();
}

/** @brief LwIP 定时器（ARP/ICMP 重传等），主循环每轮调用。 */
void svc_net_lwip_periodic(void)
{
    sys_check_timeouts();
}

int32_t svc_net_lwip_set_ip(const uint8_t ip[4], const uint8_t mask[4], const uint8_t gw[4])
{
    return NetLwipImpl::instance().set_ip(ip, mask, gw);
}

int32_t svc_net_lwip_get_ip(uint8_t ip[4], uint8_t mask[4], uint8_t gw[4])
{
    return NetLwipImpl::instance().get_ip(ip, mask, gw);
}

void svc_net_lwip_set_link(bool up)
{
    NetLwipImpl::instance().set_link(up);
}

bool svc_net_lwip_link_up(void)
{
    return NetLwipImpl::instance().link_up();
}

bool svc_net_lwip_udp_listen(uint16_t port, svc_net_udp_cb_t cb, void *ctx)
{
    return NetLwipImpl::instance().udp_listen(port, cb, ctx);
}

void svc_net_lwip_udp_close(void)
{
    NetLwipImpl::instance().udp_close();
}

int32_t svc_net_lwip_udp_sendto(const uint8_t dst[4], uint16_t port, const void *buf, uint16_t len)
{
    return NetLwipImpl::instance().udp_sendto(dst, port, buf, len);
}
