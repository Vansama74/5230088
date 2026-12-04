/**
 * @file    rec_iap.cpp
 * @brief   Recovery 0E 升级服务实现；契约见 rec_iap.h
 *
 * 分层（docs/③工程历史/②OOP路线史.md §1.5）：传输（svc::Net UDP 10011，回源/广播路由在本文件）
 * → 帧层+命令层（Common iap::Session/Parser0e）→ 存储（dev::BootMeta/Param）。
 */

#include "rec_iap.h"

#include <cstring>

#include "iap_session.hpp"
#include "iap_proto.h"
#include "hal_log.hpp"
#include "pl_net.h"
#include "hal_tick.hpp"
#include "svc_net.hpp"

namespace rec {

namespace {

constexpr std::uint8_t k_bcast[4] = {255U, 255U, 255U, 255U};

/** @brief UDP 传输实现：应答回源；广播请求 → 广播应答（docs/②架构契约/④远程升级协议.md §3.5）。 */
class UdpTransport final : public iap::Transport {
public:
    err_t send(const std::uint8_t *buf, std::uint32_t len) override
    {
        const bool bcast = (s_src[0] == 255U) && (s_src[1] == 255U) && (s_src[2] == 255U) &&
                           (s_src[3] == 255U);
        const std::uint8_t *dst = bcast ? k_bcast : s_src;

        return svc::Net::instance().udp_sendto(dst, s_src_port, buf, (std::uint16_t)len);
    }

    std::uint32_t now_ms() override
    {
        return hal::Tick::ms();
    }

    static std::uint8_t s_src[4];
    static std::uint16_t s_src_port;
};

std::uint8_t UdpTransport::s_src[4] = {0U, 0U, 0U, 0U};
std::uint16_t UdpTransport::s_src_port = IAP_UDP_PORT;

iap::Session s_session;
UdpTransport s_transport;

void on_udp(void *ctx, const std::uint8_t src_ip[4], std::uint16_t src_port,
            const void *buf, std::uint16_t len)
{
    (void)ctx;

    std::memcpy(UdpTransport::s_src, src_ip, 4U);
    UdpTransport::s_src_port = src_port;
    s_session.on_datagram(static_cast<const std::uint8_t *>(buf), len);
}

void apply_ip(const std::uint8_t ip[4], const std::uint8_t mask[4], const std::uint8_t gw[4])
{
    if (pl_net_set_ip(ip, mask, gw) != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "iap", "apply ip failed");
    }
}

} // namespace

void rec_iap_init()
{
    s_session.init(iap::Role::Recovery, &s_transport);
    s_session.set_apply_ip(apply_ip);

    if (!svc::Net::instance().udp_listen(IAP_UDP_PORT, on_udp, nullptr)) {
        hal::Log::write(hal::Log::Level::Err, "iap", "udp listen %u failed", (unsigned)IAP_UDP_PORT);
    }
    else {
        hal::Log::write(hal::Log::Level::Info, "iap", "udp %u listening", (unsigned)IAP_UDP_PORT);
    }
}

void rec_iap_poll()
{
    s_session.poll();
}

bool rec_iap_downloading()
{
    return s_session.downloading();
}

std::uint32_t rec_iap_rx_frames()
{
    return s_session.rx_frames();
}

} // namespace rec
