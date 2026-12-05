/**
 * @file    eth_dev.hpp
 * @brief   dev::Eth：以太网驱动类（docs/②架构契约/②接口契约.md（附录卷 II） §4.2 契约落地，M4'）
 *
 * 契约（改错静默致现场故障）：① receive/transmit 只在 NetAO RTC（App）或
 * 主循环（Recovery）调用；② ISR 内只投事件/置标志，不调本类；
 * ③ restart_begin/step 为分段语义（每步 ≤10ms），阻塞版 restart 保留给
 * 非 AO 调用方；④ 本类为 dev_eth/pl_eth 垫片的适配面，M6 吸收垫片。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §4.2
 */

#pragma once

#include <cstdint>

#include "err_code.h"
#include "pl_eth.h"

namespace dev {

class Eth {
public:
    static Eth &instance();

    /** @brief 板级初始化（MAC 来源、pl_eth_setup）；hw initcall 或显式调用，幂等。 */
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
    pl_eth_health_t health_poll();

    /** @brief 主循环/NetAO 周期调用：链路轮询 + 变化事件。 */
    void poll_link();

    std::int32_t receive(void *buf, std::uint16_t *len);
    err_t transmit(const void *buf, std::uint16_t len);
    std::uint32_t rx_pending() const;

    err_t set_link_cb(pl_eth_link_cb_t cb);
    err_t set_rx_cb(pl_eth_rx_cb_t cb, void *ctx);

private:
    Eth() = default;

    void mac_from_uid(std::uint8_t mac[6]);
    void link_changed(pl_eth_link_t link);

    std::uint8_t mac_[6] = {0U, 0U, 0U, 0U, 0U, 0U};
    pl_eth_link_t link_ = PL_ETH_LINK_DOWN;
    bool started_ = false;
};

} // namespace dev
