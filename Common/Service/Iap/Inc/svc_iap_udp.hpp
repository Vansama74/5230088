/**
 * @file    svc_iap_udp.hpp
 * @brief   svc::Iap 0E UDP 通道服务（App/Recovery 单一来源）：Session + UDP 传输 + 应答回源路由
 *
 * 契约（改错静默致现场故障）：① 全部入口只在 NetAO RTC（App）/主循环
 * （Recovery）调用；② 应答回源、广播请求 → 广播应答（docs/②架构契约/④远程升级协议.md §3.5）；
 * ③ 0x02 落盘后 apply_ip 接 svc::Net::set_ip 运行期生效；④ 单监听端口 10011，
 * udp_listen 幂等；角色差异经 svc::Iap::Role 注入。
 * 详见 docs/②架构契约/②接口契约.md §4.3、docs/②架构契约/④远程升级协议.md §2.2/§3.5
 */

#pragma once

#include <cstdint>

#include "svc_iap_session.hpp"

namespace svc::Iap
{

/** @brief 0E UDP 通道服务（静态方法类）：持有会话与传输静态实例。 */
class UdpIap final
{
  public:
    /** @brief 会话 init（role）+ apply_ip 回调 + UDP 10011 监听；幂等。 */
    static void init(Role role);

    /** @brief 周期调用：会话超时、0x05 完成/补发、0x06/0x07 延迟复位。 */
    static void poll();

    /** @brief 下载会话是否进行中（角色层 60s 等待 0x04 逻辑用）。 */
    static bool downloading();

    /** @brief 已收到的有效 0x05 数据帧累计数（RUN 灯数据同步闪烁用）。 */
    static std::uint32_t rx_frames();

    /** @brief UDP 数据报回调入口：捕获请求源（广播/单播回源路由）并交会话层。 */
    static void on_datagram(void *ctx, const std::uint8_t src_ip[4], std::uint16_t src_port, const void *buf,
                            std::uint16_t len);
};

} // namespace svc::Iap
