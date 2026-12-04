/**
 * @file    app_test_ao.h
 * @brief   TestAO：链路/串口测试活动对象（M3-4，包住既有测试模块）
 *
 * 契约（改错静默致现场故障）：① 10ms QTimeEvt 驱动：网络测试轮询已迁
 * NetAO（tick_services 内 app_net_test_poll），本 AO 保留串口测试轮询
 * app_uart_test_poll（模块内部按拨码 mode 自管理）；② 每 1s 心跳给 DiagAO；
 * ③ AO 内不阻塞（测试模块自身非阻塞）。
 */

#pragma once

#include "ao_base.hpp"
#include "qp_port.hpp"

namespace app {

/** @brief TestAO 单例。 */
class TestAO final : public AoBase {
public:
    static TestAO &instance();
    static void start_ao();

private:
    TestAO();
    Q_STATE_DECL(initial);
    Q_STATE_DECL(running);

    QP::QTimeEvt tick_;
    std::uint32_t hb_ticks_{0U};
    std::uint8_t mode_{0xFFU};
};

} // namespace app
