/**
 * @file    app_supervisor_ao.hpp
 * @brief   Supervisor：系统服务与模式路由（M3-2/M3-4）
 *
 * 契约（改错静默致现场故障）：① 10ms QTimeEvt 内依次执行：时钟服务
 * （hal::HseMonitor::service + 事件处理 + 串口重同步）、拨码采样（每 100ms）、
 * 心跳（每 1s）；② 时钟恢复只投 SIG_NET_REBUILD 给 NetAO，不直接重建；
 * ③ 模式 → LED 路由：mode 3 STAT 闪烁，其余常亮；④ 只发事件，不越层调用。
 */

#pragma once

#include "ao_base.hpp"
#include "hal_hse_monitor.hpp" /* hal::ClkEvents（时钟事件位掩码） */
#include "qp_port.hpp"

namespace app
{

/** @brief Supervisor 单例。 */
class Supervisor final : public AoBase<Supervisor, 16U>
{
  public:
    static Supervisor &instance();

  private:
    Supervisor();
    Q_STATE_DECL(initial);
    Q_STATE_DECL(running);

    /** @brief C3：拨码模式读取（编译期覆盖优先）。 */
    std::uint8_t read_dip_mode();

    /** @brief C3：心跳投递（每秒一次给 DiagAO）。 */
    void publish_heartbeat();

    /** @brief C3：把拨码模式投递给 TestAO（MODE_SET）。 */
    void publish_mode_to_test(std::uint8_t mode);

    /** @brief C3：把拨码模式路由为测试启动/停止（TEST_START/TEST_STOP）。 */
    void publish_test_route(std::uint8_t mode);

    /** @brief C3：模式路由入口（publish_mode_to_test + publish_test_route）。 */
    void route_mode(std::uint8_t mode);

    /** @brief 非阻塞串口重同步：每个 10ms tick 重试一次，超时强制重建。 */
    void uart_resync_step();

    /** @brief 串口重同步完成后处理挂起的时钟事件（日志 + REBUILD_DUE）。 */
    void process_clock_events();

    QP::QTimeEvt tick_;
    std::uint8_t mode_{0xFFU};
    std::uint32_t dip_ticks_{0U};
    std::uint32_t hb_ticks_{0U};
    bool link_up_{true}; /* 链路状态（阶段 LED 固定后仅保留状态，供后续诊断） */
    bool fault_{false};  /* 健康故障状态（同上） */
    bool uart_resync_active_{false};
    std::uint32_t uart_resync_deadline_ms_{0U};
    hal::ClkEvents pending_clk_events_{};
};

} // namespace app
