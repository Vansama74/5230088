/**
 * @file    app_led_ao.h
 * @brief   LedAO：指示灯活动对象（M3-1 起，替代主循环 LED 轮询）
 *
 * 契约（改错静默致现场故障）：① AO 只通过事件驱动，禁止外部直接调用状态机；
 * ② 100ms QTimeEvt 驱动两灯翻转，STAT 常亮、RUN 心跳由 INIT 建立；
 * ③ 外部设置模式一律投 SIG_LED_SET（载荷 EvtLed），不直接写设备；
 * ④ 每 1s 向 DiagAO 投递 SIG_HEARTBEAT；AO 不阻塞、不打印。
 */

#pragma once

#include "ao_base.hpp"
#include "qp_port.hpp"

namespace app {

/** @brief LedAO 单例（静态存储；首次调用必须在 QF::init 之后）。 */
class LedAO final : public AoBase {
public:
    static LedAO &instance();

    /** @brief 创建静态任务/队列并启动（由 ao_boot 按序调用）。 */
    static void start_ao();

private:
    LedAO();
    Q_STATE_DECL(initial);
    Q_STATE_DECL(running);

    QP::QTimeEvt tick_;          /**< 100ms：翻转/心跳节拍 */
    std::uint32_t hb_ticks_{0U};
};

} // namespace app
