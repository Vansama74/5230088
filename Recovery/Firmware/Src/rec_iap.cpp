/**
 * @file    rec_iap.cpp
 * @brief   Recovery 0E 升级服务实现；契约见 rec_iap.h
 *
 * 分层（git 历史（原 31 册，已删除）§1.5）：传输（Common svc::Iap::UdpIap，
 * 传输层去重）→ 帧层+会话层（Common svc::Iap 的 Session/Parser0e）→ 存储
 * （dev::BootMeta/Param）。本层只注入角色（Role=Recovery）与转发主循环钩子。
 */

#include "rec_iap.h"

#include "svc_iap_udp.hpp"

namespace rec
{

void rec_iap_init()
{
    svc::Iap::UdpIap::init(svc::Iap::Role::Recovery);
}

void rec_iap_poll()
{
    svc::Iap::UdpIap::poll();
}

bool rec_iap_downloading()
{
    return svc::Iap::UdpIap::downloading();
}

std::uint32_t rec_iap_rx_frames()
{
    return svc::Iap::UdpIap::rx_frames();
}

} // namespace rec
