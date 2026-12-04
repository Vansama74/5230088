/**
 * @file    eth_dev.cpp
 * @brief   dev::Eth 实现：dev_eth/pl_eth 垫片的类适配面（M6 吸收垫片）
 */

#include "eth_dev.hpp"

#include "dev_eth.h"

namespace dev {

Eth &Eth::instance()
{
    static Eth s_inst;

    return s_inst;
}

void Eth::init()
{
    dev_eth_init();
}

err_t Eth::start()
{
    return dev_eth_start();
}

err_t Eth::stop()
{
    return pl_eth_stop();
}

err_t Eth::restart()
{
    return dev_eth_restart();
}

err_t Eth::restart_begin()
{
    return dev_eth_restart_begin();
}

err_t Eth::restart_step()
{
    return dev_eth_restart_step();
}

err_t Eth::get_mac(std::uint8_t mac[6])
{
    return dev_eth_get_mac(mac);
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
    return dev_eth_link_up();
}

pl_eth_health_t Eth::health_poll()
{
    return dev_eth_health_poll();
}

void Eth::poll_link()
{
    dev_eth_poll_link();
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
