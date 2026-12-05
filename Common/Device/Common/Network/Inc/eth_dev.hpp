/**
 * @file    eth_dev.hpp
 * @brief   dev::Eth：板级以太网策略（M12-b：聚合 hal::EthMac/hal::EthPhy）
 *
 * 契约（改错静默致现场故障）：① receive/transmit 只在 NetAO RTC（App）或
 * 主循环（Recovery）调用；② ISR 内只投事件/置标志，不调本类；
 * ③ restart_begin/step 为分段语义（每步 ≤10ms），阻塞版 restart 保留给
 * 非 AO 调用方；④ 公开头只暴露自研类型，不包含旧 C 面头或厂商类型（#32）。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §4.2
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal
{
enum class LinkState : std::uint8_t;
}

namespace dev
{

/** @brief 链路状态；Down 之外为自协商结果（Up10/Up100 不区分半/全双工）。 */
enum class LinkState : std::uint8_t
{
    Down = 0U,
    Up10,
    Up100
};

/** @brief 网络底层健康故障码；HealthInfo.fault 的取值，非 Ok 由上层热重启。 */
enum class HealthFault : std::uint8_t
{
    Ok = 0U,
    RxStall,
    TxStall,
    Phy,
    DmaFatal
};

struct HealthInfo
{
    std::uint8_t fault; /**< HealthFault 取值 */
    std::uint32_t count;
};

/** @brief 链路状态变化回调（任务上下文）；参数为当前链路状态。 */
using LinkCb = void (*)(LinkState state, void *ctx);
/** @brief 收到帧回调（ISR 上下文，只允许投事件）。 */
using RxReadyCb = void (*)(void *ctx);

/** @brief L4：板级策略（MAC 来源/启动顺序/链路日志/分段重启）；底层在 hal::EthMac。 */
class Eth
{
  public:
    static Eth &instance();

    /** @brief 板级初始化（MAC 来源、hal::EthMac::setup）；hw initcall 或显式调用，幂等。 */
    void init();

    /** @brief 启动收发与 netif：≤3s 等链路，ERR_TIMEOUT 可恢复（插线自恢复）。 */
    err_t start();

    /** @brief 停止 DMA 收发并置 netif down。 */
    err_t stop();

    /** @brief 阻塞重建（非 AO 调用方保留旧语义）。 */
    err_t restart();

    /** @brief 分段重建：开始/推进（AO 每 10ms 一步）。 */
    err_t restart_begin();
    err_t restart_step();

    err_t get_mac(std::uint8_t mac[6]);

    std::uint32_t link_mbps() const;
    bool link_full_duplex() const;
    bool link_up() const;
    HealthInfo health_poll();

    /** @brief 主循环/NetAO 周期调用：链路轮询 + 变化事件。 */
    void poll_link();

    std::int32_t receive(void *buf, std::uint16_t *len);
    err_t transmit(const void *buf, std::uint16_t len);
    std::uint32_t rx_pending() const;

    err_t set_link_cb(LinkCb cb, void *ctx);
    err_t set_rx_cb(RxReadyCb cb, void *ctx);

  private:
    Eth() = default;

    void mac_from_uid(std::uint8_t mac[6]);
    void link_changed(LinkState link);
    /* EthMac 链路回调入口（hal 类型只在签名出现，头文件不依赖 hal 头） */
    static void link_cb_trampoline(hal::LinkState link, void *ctx);

    std::uint8_t mac_[6] = {0U, 0U, 0U, 0U, 0U, 0U};
    LinkState link_ = LinkState::Down;
    bool started_ = false;
    std::uint32_t last_poll_ms_ = 0U;
};

} // namespace dev
