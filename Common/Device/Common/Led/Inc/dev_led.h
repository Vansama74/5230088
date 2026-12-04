/**
 * @file    dev_led.h
 * @brief   板载指示灯对象：两灯独立模式与翻转状态机（C++ 类接口）
 *
 * 契约（改错静默致现场故障）：① init_driver 先写灭电平再切输出（防毛刺）；
 * ② set() 即时生效，翻转由 poll() 在任务循环体驱动（存活语义：调用方卡死即停闪）；
 * ③ 每个灯只接受其允许的模式子集（STAT 无心跳、RUN 无闪烁），非法模式归一为 Off；
 * ④ poll() 非阻塞、可 1ms 周期调用；tick 晚到只补翻一次，不追帧。
 * 详见 docs/10_AO架构接口设计.md §4.1、docs/02_HAL_BSP接口设计.md §3.2
 */

#pragma once

#include <cstdint>

namespace dev {

/** @brief LED 显示模式：一次 set 后由 poll() 周期刷新。 */
enum class LedMode : std::uint8_t {
    Off = 0,
    Solid,
    Blink500ms,
    Blink2s,
    Heartbeat1s,
};

/** @brief 单灯对象：STAT（蓝）与 RUN（红）各自持有模式与相位。 */
class Led final {
public:
    /** @brief STAT 状态灯（PE0，蓝）：Off/Solid/Blink500ms/Blink2s。 */
    static Led &stat();

    /** @brief 运行灯（PE1，红）：Off/Heartbeat1s。 */
    static Led &run();

    /** @brief hw_dev initcall：两灯 GPIO 初始化（幂等）。 */
    static void init_driver();

    /** @brief 设置模式并即时生效；非法子集归一为 Off。 */
    void set(LedMode mode);

    /** @brief 周期调用：到点翻转（非阻塞）。 */
    void poll();

private:
    constexpr Led(std::uint8_t port, std::uint8_t pin, std::uint8_t valid_mask)
        : port_(port), pin_(pin), valid_mask_(valid_mask)
    {
    }

    static std::uint32_t toggle_interval_ms(LedMode mode);

    std::uint8_t port_;             /**< 端口编号 0..4 */
    std::uint8_t pin_;              /**< 引脚 0..15 */
    std::uint8_t valid_mask_;       /**< 允许模式位掩码（1 << LedMode） */
    LedMode mode_{LedMode::Off};    /**< 当前模式 */
    std::uint32_t next_toggle_ms_{0U};
};

} // namespace dev
