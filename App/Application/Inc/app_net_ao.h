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

#include "ao_base.hpp"
#include "qequeue.hpp"
#include "qp_port.hpp"

namespace app {

/** @brief NetAO 单例。 */
class NetAO final : public AoBase {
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

    Q_STATE_DECL(waiting_link);
    Q_STATE_DECL(restarting);

    /** @brief 发布 LINK_UP/DOWN 给 Supervisor 与 Diag。 */
    void publish_link(bool up, bool via_selfheal);

    /** @brief 发布 HEALTH_FAULT 给 Supervisor 与 Diag。 */
    void publish_health(std::uint8_t fault, std::uint32_t count);

    /** @brief 10ms 节拍内的公共收包/测试/心跳。 */
    void tick_services();

    /** @brief 进入分段重启（begin + 由 NET_TICK 推进）。 */
    void begin_restart();

    QP::QTimeEvt tick_;          /**< 10ms 协议节拍 */
    QP::QTimeEvt link_;          /**< 1s 链路轮询 */
    QP::QEQueue defer_q_;        /**< RESTARTING 期间延迟命令（QDEFER/QRECALL） */
    std::uint32_t hb_ticks_{0U};
    std::uint32_t down_since_ms_{0U};
    bool link_up_{false};
    bool via_selfheal_{false};
    bool restart_begun_{false};
    std::uint32_t restart_backoff_ms_{5000U};
    std::uint32_t restart_due_ms_{0U};
    std::uint32_t restart_count_{0U};
};

} // namespace app
