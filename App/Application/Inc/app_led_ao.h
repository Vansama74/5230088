/**
 * @file    app_led_ao.h
 * @brief   LedAO：指示灯活动对象（M3-1 首个 AO，替代主循环 LED 轮询）
 *
 * 契约（改错静默致现场故障）：① AO 只通过事件驱动，禁止外部直接调用状态机；
 * ② 100ms QTimeEvt 驱动两灯翻转，STAT 常亮、RUN 心跳由 INIT 建立；
 * ③ 外部设置模式一律投 SIG_LED_SET（载荷 EvtLed），不直接写设备；
 * ④ 本 AO 不阻塞、不打印；状态变化由 Diag 侧观测（后续里程碑）。
 */

#pragma once

#include "qp_port.hpp"

namespace app {

/** @brief LedAO 单例（静态存储；首次调用必须在 QF::init 之后）。 */
class LedAO final : public QP::QActive {
public:
    static LedAO &instance();

private:
    LedAO();
    Q_STATE_DECL(initial);
    Q_STATE_DECL(running);

    QP::QTimeEvt tick_;
};

} // namespace app
