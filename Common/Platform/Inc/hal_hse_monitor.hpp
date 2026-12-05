/**
 * @file    hal_hse_monitor.hpp
 * @brief   HSE 停振恢复状态观测类（docs/②架构契约/①架构与总规划.md §4.15.4，裁决 #28）
 *
 * 实施口径（2026-12-05）：观测封装形态——pl_sys 的停振状态机（板上实证的时钟
 * 兜底逻辑）保留不动，本类提供状态转移的可观测面（Stable/Lost 沿检测 + 累计
 * 计数 + 周期服务转发）。「恢复策略注入」的完整形态待板上验证阶段评估迁移。
 *
 * 契约：① service() 在主循环毫秒级周期调用（转发 pl_sys_clk_service）；
 * ② state()/lost_count() 供日志/统计观测；③ 调试纪律：本类是 HSE 间歇停振
 * 硬件故障的软件侧观察点，板上观测须单次长间隔读寄存器（docs/③工程历史/
 * ③Agent交接说明.md §3）。
 */

#pragma once

#include <cstdint>

namespace hal {

/** @brief HSE 停振恢复状态观测。 */
class HseMonitor final {
public:
    /** @brief 观测状态。 */
    enum class State : std::uint8_t {
        Stable = 0U,    /**< HSE 正常，PLL 由 HSE 驱动 */
        Lost,           /**< HSE 失效（硬件兜底/降频运行中） */
    };

    static HseMonitor &instance();

    /** @brief hw_pl：读 RCC/pl_sys 状态初始化（幂等）。 */
    void init();

    /** @brief 当前观测状态。 */
    State state() const;

    /** @brief 累计停振次数（每次 Stable→Lost 沿 +1）。 */
    std::uint32_t lost_count() const;

    /** @brief 主循环周期服务：转发 pl_sys_clk_service() + 沿检测更新状态。 */
    void service();

private:
    HseMonitor() = default;

    State state_ = State::Stable;
    std::uint32_t lost_count_ = 0U;
    bool inited_ = false;
};

} // namespace hal
