/**
 * @file    ao_events.hpp
 * @brief   AO 信号表与事件载荷（M3-1 起，docs/10 §2 的落地起点）
 *
 * 契约（改错静默致现场故障）：① 信号值唯一且不得占用 QP 保留区（0..3）；
 * ② 载荷结构必须 trivial（Q_NEW 只分配不构造）；③ 载荷尺寸必须落入对应池块；
 * ④ 新增信号同步更新 docs/10 §2.1 与消费方处理器。
 */

#pragma once

#include <cstdint>

#include "qp_port.hpp"

namespace ao_evt {

/* ---- 信号（与 docs/10 §2.1 对齐） ---- */
static constexpr QP::QSignal SIG_TIMEOUT  = QP::Q_USER_SIG;  /**< 4：TimeEvt 到期 */
static constexpr QP::QSignal SIG_LED_SET  = 0x0120U;         /**< LedAO 模式设置 */

/* ---- 载荷 ---- */
struct EvtLed : QP::QEvt {
    std::uint8_t stat_mode; /**< dev::LedMode 数值 */
    std::uint8_t run_mode;  /**< dev::LedMode 数值 */
};

static_assert(sizeof(EvtLed) <= 16U, "EvtLed must fit the small pool (16B)");

} // namespace ao_evt
