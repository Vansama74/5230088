/**
 * @file    dev_input_monitor.hpp
 * @brief   DI 轮询驱动 + ADC 采样触发 + 事件投递（docs/②架构契约/①架构与总规划.md §4.10）
 *
 * 契约：① poll 由 Supervisor 10ms 节拍调用（#20）；② 事件经 set_event_sink 注入
 * 的 sink 投递（类不感知 QP，#15）；③ 产生事实、不决定去向（路由决策在 Supervisor）。
 */

#pragma once

#include <cstdint>

namespace dev {

/** @brief 事件投递签名（#23 统一 sink：ISR/周期上下文只投事件/置标志）。 */
using EventSink = void (*)(const void *evt, void *ctx);

/** @brief DI 变化事件载荷（EvtDiChange 对应，16B 池内）。 */
struct DiChangeEvt {
    std::uint16_t changed; /**< 变化位图 */
    std::uint16_t state;   /**< 稳定位图 */
};

/** @brief ADC 完成事件载荷（EvtAdcDone 对应，16B 池内）。 */
struct AdcDoneEvt {
    std::uint8_t ch_mask;          /**< 本轮完成通道位图（低 4 位） */
    std::uint8_t pad;
    std::uint16_t value[4];        /**< 通道快照（原始码） */
};

/** @brief 输入监视：DI 轮询 + 事件投递。 */
class InputMonitor final {
public:
    static InputMonitor &instance();

    /** @brief 由 Supervisor start_ao 时调用（依赖事件池就绪）：注册事件订阅
     *  （#29 多订阅：小型订阅表，上限 8，同 pl_net 监听器思路）。 */
    void subscribe(EventSink sink, void *ctx);

    /** @brief 周期驱动（Supervisor 10ms 节拍）：Di::poll + 变化→事件。 */
    void poll();

private:
    InputMonitor() = default;

    static constexpr std::uint8_t k_max_subscribers = 8U;

    struct Sub {
        EventSink sink = nullptr;
        void *ctx = nullptr;
    };

    Sub subs_[k_max_subscribers];
    std::uint16_t last_state_ = 0U;
    bool inited_ = false;
};

} // namespace dev
