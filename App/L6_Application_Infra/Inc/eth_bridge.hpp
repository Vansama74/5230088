/**
 * @file    eth_bridge.hpp
 * @brief   app::EthBridge：以太网 ISR/链路 → QP 事件的桥接（docs/②架构契约/②接口契约.md §3.1/§5.6）
 *
 * 契约（改错静默致现场故障）：① 桥接回调内只允许 Q_NEW/Q_NEW_X → 填载荷 →
 * post/postx_ → 失败计数；② init() 在 app_ao_start 的 AO 启动序列内、
 * NetAO::start() 之后显式调用（不注册 sw_initcall）；③ dev::Eth 保持纯回调
 * 接口，本类不新增桥接抽象；④ 独立类、不并入 NetAO。
 */

#pragma once

#include <cstdint>

namespace hal
{
enum class LinkState : std::uint8_t; /* 完整定义在 hal_eth_mac.hpp（实现侧经 eth_dev.hpp 引入） */
}

namespace app
{

class NetAO;
class Supervisor;
class LedAO;
class DiagAO;

/** @brief 以太网事件桥：rx_ready_cb → SIG_RX_READY（NetAO）；
 *  link_cb → SIG_LINK_UP/DOWN（Supervisor/Led/Diag）。 */
class EthBridge final
{
  public:
    /** @brief 注入四 AO 引用并注册 dev::Eth 回调（composition root 显式接线）。 */
    static void init(NetAO &net_ao, Supervisor &supervisor, LedAO &led_ao, DiagAO &diag_ao);

  private:
    /** @brief 以太网 RX 就绪回调（ISR 上下文）：只投 SIG_RX_READY。 */
    static void rx_ready_isr(void *ctx);

    /** @brief 链路变化回调（任务上下文：EthMac 链路轮询内）：转投 SIG_LINK_UP/DOWN。 */
    static void link_cb(hal::LinkState link, void *ctx);

    static NetAO *s_net_ao;
    static Supervisor *s_supervisor;
    static LedAO *s_led_ao;
    static DiagAO *s_diag_ao;
};

} // namespace app
