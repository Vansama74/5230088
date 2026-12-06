/**
 * @file    eth_dev.hpp
 * @brief   dev::Eth：板级以太网策略（M12-b：聚合 hal::EthMac/hal::EthPhy）
 *
 * 契约（改错静默致现场故障）：① receive/transmit 只在 NetAO RTC（App）或
 * 主循环（Recovery）调用；② ISR 内只投事件/置标志，不调本类；
 * ③ restart_begin/step 为分段语义（每步 ≤10ms），阻塞版 restart 保留给非 AO 调用方；
 * ④ 公开头只暴露自研类型，不包含旧 C 面头或厂商类型（#32）。
 * M13 ① 类壳收归：链路回调收归私有静态成员；ISR 锁存豁免清单见 eth_dev.cpp 文件头。详见 docs/②架构契约/②接口契约.md §3.1
 */

#pragma once

#include <cstdint>

#include "err_code.h"
#include "hal_eth_mac.hpp" /* LinkState/HealthFault/HealthInfo 单一来源（§3.1 约束⑨） */

namespace dev
{

/* 类型收口（§3.1 约束⑨）：LinkState/HealthFault/HealthInfo/LinkCb/RxReadyCb
   唯一定义在 hal::EthMac（hal_eth_mac.hpp），本层以别名引用。 */
using LinkState = hal::LinkState;
using HealthFault = hal::HealthFault;
using HealthInfo = hal::HealthInfo;
using LinkCb = hal::LinkCb;
using RxReadyCb = hal::RxReadyCb;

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

    err_t receive(void *buf, std::uint16_t &len);
    err_t transmit(const void *buf, std::uint16_t len);
    std::uint32_t rx_pending() const;

    err_t set_link_cb(LinkCb cb, void *ctx);
    err_t set_rx_ready_cb(RxReadyCb cb, void *ctx);

  private:
    Eth() = default;

    void mac_from_uid(std::uint8_t mac[6]);
    void link_changed(LinkState link);
    /* EthMac 链路回调入口（LinkState 收口 hal 单一来源） */
    static void link_cb_trampoline(hal::LinkState link, void *ctx);

    std::uint8_t mac_[6] = {0U, 0U, 0U, 0U, 0U, 0U};
    LinkState link_ = LinkState::Down;
    bool started_ = false;
    std::uint32_t last_poll_ms_ = 0U;

    /* 用户链路回调（set_link_cb 登记，单槽覆盖；任务上下文，见文件头豁免清单） */
    static LinkCb link_cb_;
    static void *link_cb_ctx_;
};

} // namespace dev
