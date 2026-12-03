/**
 * @file    app_supervisor_ao.h
 * @brief   Supervisor：系统服务与模式路由（M3-2/M3-4）
 *
 * 契约（改错静默致现场故障）：① 10ms QTimeEvt 内依次执行：时钟服务
 * （pl_sys_clk_service + 事件处理 + 串口重同步）、拨码采样（每 100ms）、
 * 心跳（每 1s）；② 时钟恢复只投 SIG_NET_REBUILD 给 NetAO，不直接重建；
 * ③ 模式 → LED 路由：mode 3 STAT 闪烁，其余常亮；④ 只发事件，不越层调用。
 */

#pragma once

#include "qp_port.hpp"

namespace app {

/** @brief Supervisor 单例。 */
class Supervisor final : public QP::QActive {
public:
    static Supervisor &instance();
    static void start_ao();

private:
    Supervisor();
    Q_STATE_DECL(initial);
    Q_STATE_DECL(running);

    QP::QTimeEvt tick_;
    std::uint8_t mode_{0xFFU};
    std::uint32_t dip_ticks_{0U};
    std::uint32_t hb_ticks_{0U};
};

} // namespace app
