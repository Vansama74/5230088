/**
 * @file    app_iap.cpp
 * @brief   App 0E 升级服务实现；契约见 app_iap.h
 */

#include "app_iap.h"

#include <cstring>

#include "boot_record.h"
#include "dev_bootmeta.hpp"
#include "fw_version.h"
#include "iap_proto.h"
#include "iap_session.hpp"
#include "hal_log.hpp"
#include "pl_rtc_bkp.h"
#include "hal_tick.hpp"
#include "svc_net.hpp"

namespace app {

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
    (void)svc::Net::instance().set_ip(ip, mask, gw);
}

} // namespace

IapService &IapService::instance()
{
    static IapService s_inst;

    return s_inst;
}

void IapService::init()
{
    s_session.init(iap::Role::App, &s_transport);
    s_session.set_apply_ip(apply_ip);

    if (!svc::Net::instance().udp_listen(IAP_UDP_PORT, on_udp, nullptr)) {
        hal::Log::write(hal::Log::Level::Err, "iap", "udp listen %u failed", (unsigned)IAP_UDP_PORT);
    }
}

void IapService::poll()
{
    s_session.poll();
}

void app_ota_confirm()
{
    dev_bootmeta_t m = {};
    (void)dev::BootMeta::instance().read(m);

    const bool need_write = ((m.flags & BOOT_FLAG_APP_UNCONFIRMED) != 0U) ||
                            (m.fail_count != 0U) ||
                            (m.update_sta == BOOT_STATE_FAILED) ||
                            (std::memcmp(m.app_version, FW_VERSION, sizeof(FW_VERSION) - 1U) != 0);

    if (need_write) {
        m.flags &= ~BOOT_FLAG_APP_UNCONFIRMED;
        m.fail_count = 0U;
        /* App 已存活并自检通过：FAILED → IDLE（docs/②架构契约/③Flash分区与Bootloader.md 状态机允许，0x03 恢复状态 0）。
           否则 0x03 永远上报状态 2（2026-12-04 板上实证：Boot 在 App 崩后写 FAILED，
           随后 FAILED 分支又跳回完好的 App，meta 停在 FAILED）。 */
        if (m.update_sta == BOOT_STATE_FAILED) {
            m.update_sta = BOOT_STATE_IDLE;
        }
        /* 版本回写：安装时未声明版本（0x04 无 version）时由 App 首启写回（docs/②架构契约/③Flash分区与Bootloader.md §10.5） */
        std::memset(m.app_version, 0, sizeof(m.app_version));
        std::memcpy(m.app_version, FW_VERSION, sizeof(FW_VERSION) - 1U);
        (void)dev::BootMeta::instance().write(m);
        hal::Log::write(hal::Log::Level::Info, "ota", "confirm %s", FW_VERSION);
    }
    (void)pl_rtc_bkp_write(1U, 0U); /* 清 DR1 日志镜像 */
}

} // namespace app
