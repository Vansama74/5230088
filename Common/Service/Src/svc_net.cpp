/**
 * @file    svc_net.cpp
 * @brief   svc::Net 实现：netif 管理、IP 配置与 UDP 通道；不含任何 LwIP 头文件
 *
 * 唯一允许包含 lwip 头文件的编译单元是 svc_net_lwip.cpp（docs/②架构契约/②接口契约.md §4.1 约束③）；
 * 本文件只做状态机与转发（接口见 svc_net_internal.h）。
 * 详见 docs/②架构契约/②接口契约.md §4.1
 */

#include "svc_net.hpp"

#include "board_config.h"
#include "err_code.h"
#include "hal_eth_mac.hpp"
#include "initcall.h"
#include "svc_net_internal.h"

/* 常量单一来源（docs/③工程历史/①工程规范与构建.md §5.1 第 2 条）：svc_net_internal.h 的
   SVCNET_ERR_* 是 err_code.h 的隔离复刻（svc_net_lwip.cpp 的 lwip err_t 冲突，
   不能包含 err_code.h），取值必须与 Kernel err_code.h 一致——本 TU 同时可见
   两侧定义，编译期挂钩。 */
static_assert(SVCNET_ERR_NOMEM == ERR_NOMEM, "SVCNET_ERR_NOMEM must equal ERR_NOMEM");
static_assert(SVCNET_ERR_IO == ERR_IO, "SVCNET_ERR_IO must equal ERR_IO");
static_assert(SVCNET_ERR_NOT_FOUND == ERR_NOT_FOUND, "SVCNET_ERR_NOT_FOUND must equal ERR_NOT_FOUND");
static_assert(SVCNET_ERR_STATE == ERR_STATE, "SVCNET_ERR_STATE must equal ERR_STATE");

/* 帧尺寸对偶（契约 §2.9 约束⑦）：svc_net_lwip.cpp 断 PBUF_POOL_BUFSIZE >= SVCNET_FRAME_BUF_SIZE，
   本处断 SVCNET_FRAME_BUF_SIZE == hal::EthMac::k_frame_buf_size——链式成立，任一侧改动编译期拦截。 */
static_assert(SVCNET_FRAME_BUF_SIZE == hal::EthMac::k_frame_buf_size,
              "SVCNET_FRAME_BUF_SIZE must equal hal::EthMac::k_frame_buf_size");

namespace svc
{
namespace
{

const std::uint8_t k_default_ip[4] = {BOARD_ETH_IP_ADDR0, BOARD_ETH_IP_ADDR1, BOARD_ETH_IP_ADDR2, BOARD_ETH_IP_ADDR3};
const std::uint8_t k_default_mask[4] = {BOARD_ETH_MASK0, BOARD_ETH_MASK1, BOARD_ETH_MASK2, BOARD_ETH_MASK3};
const std::uint8_t k_default_gw[4] = {BOARD_ETH_GW0, BOARD_ETH_GW1, BOARD_ETH_GW2, BOARD_ETH_GW3};

} // namespace

Net &Net::instance()
{
    static Net s_inst;

    return s_inst;
}

void Net::init()
{
    /* initcall 占位：netif 创建由 up() 完成（需要 dev::Eth 先给出 MAC） */
}

err_t Net::up()
{
    std::uint8_t mac[6] = {0};

    /* MAC 由 dev::Eth::init() 在 hw_dev 层写入 EthMac；这里取回并交给 netif */
    if (hal::EthMac::instance().get_mac(mac) != ERR_OK)
    {
        return ERR_STATE;
    }

    return static_cast<err_t>(svc_net_lwip_create(mac, k_default_ip, k_default_mask, k_default_gw));
}

err_t Net::down()
{
    set_link(false);
    return ERR_OK;
}

void Net::poll(std::uint32_t budget)
{
    std::uint32_t remaining = hal::EthMac::k_rx_desc_count;

    (void)budget; /* 保留参数对齐 §5.1 契约；当前集成固定一圈环深 */

    /* 批量取帧（docs/②架构契约/②接口契约.md §4.1）：把 DMA 环里已完成的帧在同一轮取完，上限一圈环深。
       1ms 轮询节拍下每轮只取 1 帧会把接收锁在 1000 帧/s，TCP 发送又被
       「每轮 1 个 ACK」锁在 1 MSS/ms；批量后一轮最多一圈环深帧，仍保证
       节拍内的喂狗/LED/日志不被饿死。 */
    while ((remaining > 0U) && svc_net_lwip_input())
    {
        remaining--;
    }

    svc_net_lwip_periodic();
}

void Net::periodic()
{
    /* 本集成 lwIP 定时器（sys_check_timeouts）在 poll() 内一并推进
       （svc_net_lwip_periodic，docs/②架构契约/②接口契约.md §4.1）；
       保留本入口对齐 docs/②架构契约/②接口契约.md §4.1 契约。 */
}

bool Net::link_up() const
{
    return svc_net_lwip_link_up();
}

void Net::set_link(bool up)
{
    svc_net_lwip_set_link(up);
}

err_t Net::set_ip(const std::uint8_t ip[4], const std::uint8_t mask[4], const std::uint8_t gw[4])
{
    if ((ip == nullptr) || (mask == nullptr) || (gw == nullptr))
    {
        return ERR_PARAM;
    }

    return static_cast<err_t>(svc_net_lwip_set_ip(ip, mask, gw));
}

err_t Net::get_ip(std::uint8_t ip[4], std::uint8_t mask[4], std::uint8_t gw[4])
{
    if ((ip == nullptr) || (mask == nullptr) || (gw == nullptr))
    {
        return ERR_PARAM;
    }

    return static_cast<err_t>(svc_net_lwip_get_ip(ip, mask, gw));
}

bool Net::udp_listen(std::uint16_t port, UdpRxCb cb, void *ctx)
{
    return svc_net_lwip_udp_listen(port, cb, ctx);
}

void Net::udp_close()
{
    svc_net_lwip_udp_close();
}

err_t Net::udp_sendto(const std::uint8_t dst[4], std::uint16_t port, const void *buf, std::uint16_t len)
{
    const std::int32_t r = svc_net_lwip_udp_sendto(dst, port, buf, len);

    return (r == 0) ? ERR_OK : static_cast<err_t>(r);
}

} // namespace svc

static void svc_net_initcall(void)
{
    svc::Net::instance().init();
}

hw_post_initcall(svc_net_initcall);

extern "C" bool svc_net_link_up_c(void)
{
    return svc::Net::instance().link_up();
}
