/**
 * @file    eth_ch32v4x_impl.cpp
 * @brief   IEth 的 ch32v4x 实现：转发 dev::Eth（内置 MAC+PHY）
 *
 * M9-b（2026-12-05）：裁决 #25/#29 ⑦ PHY 抽象首件落地。dev::Eth 已含全部
 * chip access；换 PHY 芯片时重写本文件 + dev::Eth 的 PHY 段，IEth 接口与
 * 上层零改动。
 */

#include "eth_interface.hpp"

#include "eth_dev.hpp"

namespace dev {
namespace {

class EthCh32v4xImpl final : public IEth {
public:
    err_t start() override
    {
        return Eth::instance().start();
    }

    err_t stop() override
    {
        return Eth::instance().stop();
    }

    err_t get_mac(std::uint8_t mac[6]) override
    {
        return Eth::instance().get_mac(mac);
    }

    bool link_up() const override
    {
        return Eth::instance().link_up();
    }

    void poll_link() override
    {
        Eth::instance().poll_link();
    }
};

EthCh32v4xImpl s_eth;

} // namespace

IEth &eth()
{
    return s_eth;
}

} // namespace dev
