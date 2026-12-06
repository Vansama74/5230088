/**
 * @file    svc_net.hpp
 * @brief   svc::Net：lwIP 唯一入口（M12-b 吸收 netif 管理与 lwIP 适配边界，完整封装）
 *
 * 契约（改错静默致现场故障）：① 所有入口只在 NetAO 线程（App）/主循环
 * （Recovery）调用；② UDP 回调只转储到调用方缓冲后返回，协议处理在会话
 * poll 内；③ 单监听端口（10011），重复 listen 幂等；④ lwIP 头只出现在
 * svc_net_lwip.cpp（err_t 冲突边界），本头不暴露 LwIP 类型。
 * 详见 docs/②架构契约/②接口契约.md §4.1
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace svc
{

using UdpRxCb = void (*)(void *ctx, const std::uint8_t src_ip[4], std::uint16_t src_port, const void *buf,
                         std::uint16_t len);

class Net
{
  public:
    static Net &instance();

    /** @brief initcall 占位：netif 创建由 up() 完成（需要 dev::Eth 先给出 MAC）。 */
    void init();

    /** @brief 创建 netif 并置 up；幂等。 */
    err_t up();

    /** @brief 置 netif down；幂等。 */
    err_t down();

    /** @brief 主循环轮询：批量收包（一轮最多 RX 环深度帧）→ ethernetif_input →
     *         sys_check_timeouts。有界，不阻塞、不饿死其它任务。 */
    void poll(std::uint32_t budget);

    /** @brief 保留对齐 §5.1 契约；本集成 sys_check_timeouts 在 poll() 内一并推进。 */
    void periodic();

    /** @brief 当前链路状态（netif 视角）。 */
    bool link_up() const;

    /** @brief 链路状态通知入口：netif up/down 切换；由 L6 链路桥接（app::EthBridge 链路事件）
     *        在 NetAO RTC 内调用；dev::Eth 不感知 svc::Net 的存在（契约册 §5.7 层级数据流不变量）。 */
    void set_link(bool up);

    /** @brief 运行期修改 IP/掩码/网关，立即生效（无需重启 netif）。 */
    err_t set_ip(const std::uint8_t ip[4], const std::uint8_t mask[4], const std::uint8_t gw[4]);

    /** @brief 读回当前 IP/掩码/网关。 */
    err_t get_ip(std::uint8_t ip[4], std::uint8_t mask[4], std::uint8_t gw[4]);

    /** @brief 监听 UDP 端口（幂等：重复 listen 先释放旧 pcb）；仅任务上下文调用。 */
    bool udp_listen(std::uint16_t port, UdpRxCb cb, void *ctx);

    /** @brief 释放监听 pcb。 */
    void udp_close();

    /** @brief 发送 UDP 数据报；应答回源，仅任务上下文调用。 */
    err_t udp_sendto(const std::uint8_t dst[4], std::uint16_t port, const void *buf, std::uint16_t len);

  private:
    Net() = default;
};

} // namespace svc

/* C 边界：app_net_test.cpp 直接使用 lwIP raw API，不能包含本头（err_code.h 与
   lwIP err_t 冲突），经此函数查询链路状态。 */
extern "C" bool svc_net_link_up_c(void);
