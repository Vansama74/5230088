/**
 * @file    app_net_ao.h
 * @brief   NetAO：lwIP 唯一执行上下文（LwIPMgr 模式，M3-3）
 *
 * 契约（改错静默致现场故障）：① 所有 lwIP/网络调用只允许发生在 NetAO 线程；
 * ② 以太网 ISR 只投 SIG_RX_READY；③ 10ms SIG_NET_TICK 驱动协议定时器，
 * 1s SIG_NET_LINK_POLL 驱动链路轮询；④ 重建请求走 SIG_NET_REBUILD 事件；
 * ⑤ 每 1s 向 DiagAO 投递心跳。
 */

#pragma once

#include "qp_port.hpp"

namespace app {

/** @brief NetAO 单例。 */
class NetAO final : public QP::QActive {
public:
    static NetAO &instance();

    /** @brief 创建任务/队列、注册 ETH RX 桥并启动（由 ao_boot 调用）。 */
    static void start_ao();

private:
    NetAO();
    Q_STATE_DECL(initial);
    Q_STATE_DECL(running);

    /** @brief ETH ISR 回调：只投 SIG_RX_READY。 */
    static void eth_rx_isr(void *ctx);

    /** @brief 阻塞式重建（重启期间停表，恢复后重装）；已知 RTC 债务。 */
    static void restart_network();

    QP::QTimeEvt tick_;          /**< 10ms 协议节拍 */
    QP::QTimeEvt link_;          /**< 1s 链路轮询 */
    std::uint32_t hb_ticks_{0U};
    std::uint32_t down_since_ms_{0U};
};

} // namespace app
