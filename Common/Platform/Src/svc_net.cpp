/**
 * @file    svc_net.cpp
 * @brief   svc::Net 实现：pl_net/pl_net_adapt 垫片的类适配面（M6 吸收垫片）
 */

#include "svc_net.hpp"

#include "pl_net.h"

namespace svc {

Net &Net::instance()
{
    static Net s_inst;

    return s_inst;
}

err_t Net::up()
{
    return pl_net_up();
}

err_t Net::down()
{
    return pl_net_down();
}

void Net::poll(std::uint32_t budget)
{
    pl_net_poll();
    (void)budget;
}

void Net::periodic()
{
    /* 本集成中 lwIP 定时器（sys_check_timeouts）在 poll() 内一并推进
       （pl_net_poll → pl_net_adapt_periodic，docs/②架构契约/②接口契约.md §6.2）；
       保留本入口对齐 docs/②架构契约/②接口契约.md（附录卷 II） §5.1 契约，M6 吸收垫片时再拆分。 */
}

bool Net::link_up() const
{
    return pl_net_link_up();
}

err_t Net::set_ip(const std::uint8_t ip[4], const std::uint8_t mask[4],
                  const std::uint8_t gw[4])
{
    return pl_net_set_ip(ip, mask, gw);
}

err_t Net::get_ip(std::uint8_t ip[4], std::uint8_t mask[4], std::uint8_t gw[4])
{
    return pl_net_get_ip(ip, mask, gw);
}

bool Net::udp_listen(std::uint16_t port, UdpRxCb cb, void *ctx)
{
    return pl_net_udp_listen(port, reinterpret_cast<pl_net_udp_rx_cb_t>(cb), ctx);
}

void Net::udp_close()
{
    pl_net_udp_close();
}

err_t Net::udp_sendto(const std::uint8_t dst[4], std::uint16_t port,
                      const void *buf, std::uint16_t len)
{
    return pl_net_udp_sendto(dst, port, buf, len);
}

} // namespace svc
