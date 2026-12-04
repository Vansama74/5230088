/**
 * @file    svc_net.hpp
 * @brief   svc::Net：lwIP 唯一入口（LwIPMgr 封装，docs/②架构契约/②接口契约.md（附录卷 II） §5.1 + UDP 扩展）
 *
 * 契约（改错静默致现场故障）：① 所有入口只在 NetAO 线程（App）/主循环
 * （Recovery）调用；② UDP 回调只转储到调用方缓冲后返回，协议处理在会话
 * poll 内；③ 单监听端口（10011），重复 listen 幂等；
 * ④ 本类是 pl_net/pl_net_adapt 垫片的适配面，M6 吸收垫片。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §5.1
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace svc {

using UdpRxCb = void (*)(void *ctx, const std::uint8_t src_ip[4], std::uint16_t src_port,
                         const void *buf, std::uint16_t len);

class Net {
public:
    static Net &instance();

    err_t up();
    err_t down();
    void poll(std::uint32_t budget);            /* 批量取帧 + lwIP 定时器 */
    void periodic();                            /* sys_check_timeouts（10ms 粒度） */
    bool link_up() const;

    err_t set_ip(const std::uint8_t ip[4], const std::uint8_t mask[4],
                 const std::uint8_t gw[4]);
    err_t get_ip(std::uint8_t ip[4], std::uint8_t mask[4], std::uint8_t gw[4]);

    bool udp_listen(std::uint16_t port, UdpRxCb cb, void *ctx);
    void udp_close();
    err_t udp_sendto(const std::uint8_t dst[4], std::uint16_t port,
                     const void *buf, std::uint16_t len);

private:
    Net() = default;
};

} // namespace svc
