/**
 * @file    svc_iap_udp.cpp
 * @brief   svc::Iap 0E UDP 通道服务实现；契约见 svc_iap_udp.hpp
 *
 * 原 App/Recovery 两份逐字一致的 UdpTransport/on_udp/apply_ip 收归本 TU
 * （IAP 传输层去重）；角色差异（App/Recovery 监听日志口径）经
 * svc::Iap::Role 注入。会话/传输为静态存储（docs/②架构契约/②接口契约.md §0.2）。
 */

#include "svc_iap_udp.hpp"

#include <cstring>

#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "iap_proto.h"
#include "svc_net.hpp"

namespace svc::Iap
{
namespace
{

constexpr std::uint8_t k_bcast[4] = {255U, 255U, 255U, 255U};

/** @brief UDP 传输实现：应答回源；广播请求 → 广播应答（docs/②架构契约/④远程升级协议.md §3.5）。 */
class UdpTransport final : public Transport
{
  public:
    err_t send(const std::uint8_t *buf, std::uint32_t len) override
    {
        const bool bcast = (s_src[0] == 255U) && (s_src[1] == 255U) && (s_src[2] == 255U) && (s_src[3] == 255U);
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

Session s_session;
UdpTransport s_transport;

/* 0x02 落盘后运行期生效（App/Recovery 同口径：失败必须可见） */
void apply_ip(const std::uint8_t ip[4], const std::uint8_t mask[4], const std::uint8_t gw[4])
{
    if (svc::Net::instance().set_ip(ip, mask, gw) != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "iap", "apply ip failed");
    }
}

} // namespace

void UdpIap::on_datagram(void *ctx, const std::uint8_t src_ip[4], std::uint16_t src_port, const void *buf,
                         std::uint16_t len)
{
    (void)ctx;

    std::memcpy(UdpTransport::s_src, src_ip, 4U);
    UdpTransport::s_src_port = src_port;
    s_session.on_datagram(static_cast<const std::uint8_t *>(buf), len);
}

void UdpIap::init(Role role)
{
    s_session.init(role, &s_transport);
    s_session.set_apply_ip(apply_ip);

    if (!svc::Net::instance().udp_listen(IAP_UDP_PORT, &UdpIap::on_datagram, nullptr))
    {
        hal::Log::write(hal::Log::Level::Err, "iap", "udp listen %u failed", (unsigned)IAP_UDP_PORT);
    }
    else if (role == Role::Recovery)
    {
        hal::Log::write(hal::Log::Level::Info, "iap", "udp %u listening", (unsigned)IAP_UDP_PORT);
    }
}

void UdpIap::poll()
{
    s_session.poll();
}

bool UdpIap::downloading()
{
    return s_session.downloading();
}

std::uint32_t UdpIap::rx_frames()
{
    return s_session.rx_frames();
}

} // namespace svc::Iap
