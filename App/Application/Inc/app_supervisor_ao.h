/**
 * @file    app_supervisor_ao.h
 * @brief   Supervisor：拨码采样与模式路由（M3-2）
 *
 * 契约（改错静默致现场故障）：① 100ms QTimeEvt 采样拨码，变化才投事件；
 * ② 模式 → LED 路由：mode 3（串口测试）STAT 闪烁，其余 STAT 常亮；
 * ③ 每 1s 向 DiagAO 投递心跳；④ 只发事件，不直接调用其他 AO 的内部接口。
 */

#pragma once

#include "qp_port.hpp"

namespace app {

/** @brief Supervisor 单例。 */
class Supervisor final : public QP::QActive {
public:
    static Supervisor &instance();

    /** @brief 创建任务/队列并启动（由 ao_boot 按序调用）。 */
    static void start_ao();

private:
    Supervisor();
    Q_STATE_DECL(initial);
    Q_STATE_DECL(running);

    QP::QTimeEvt tick_;
    std::uint8_t mode_{0xFFU};      /**< 上次模式；0xFF = 初值哨兵 */
    std::uint32_t hb_ticks_{0U};
};

} // namespace app
