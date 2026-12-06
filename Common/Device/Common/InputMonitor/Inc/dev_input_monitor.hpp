/**
 * @file    dev_input_monitor.hpp
 * @brief   DI 轮询驱动 + ADC 采样触发 + 事件通知（docs/②架构契约/①架构与总规划.md §4.10）
 *
 * 契约：① poll 由 Supervisor 10ms 节拍调用（#20）；② 变化经 subscribe 注入的 sink 通知（类不感知 QP，#15）；
 * ③ 产生事实、不决定去向（路由决策在 Supervisor）。
 * 载荷收口（docs/②架构契约/②接口契约.md §5.4 ⑤）：本层只发「有事实」通知、不携带载荷——
 * app::EvtDiChange/EvtAdcDone 由 App 侧桥接在 Supervisor RTC 内从 dev::Di/hal::Adc 读取后构造（同 hal::Adc done_cb 先例）；
 * Device 不得引用 App 头（docs/②架构契约/②接口契约.md §5.7 白名单）。
 */

#pragma once

#include <cstdint>

namespace dev
{

/** @brief 事件通知签名（同 hal::Adc done_cb / hal::Usart rx_notify 口径：
 *  只通知事实发生，载荷由消费方在其 RTC 内自取）。 */
using EventSink = void (*)(void *ctx);

/** @brief 输入监视：DI 轮询 + 事件通知。 */
class InputMonitor final
{
  public:
    static InputMonitor &instance();

    /** @brief 由 Supervisor start_ao 时调用（依赖事件池就绪）：注册事件订阅
     *  （#29 多订阅：小型订阅表，上限 8，同 pl_net 监听器思路）。 */
    void subscribe(EventSink sink, void *ctx);

    /** @brief 周期驱动（Supervisor 10ms 节拍）：Di::poll + 变化→通知。 */
    void poll();

  private:
    InputMonitor() = default;

    static constexpr std::uint8_t k_max_subscribers = 8U;

    struct Sub
    {
        EventSink sink = nullptr;
        void *ctx = nullptr;
    };

    Sub subs_[k_max_subscribers];
    std::uint16_t last_state_ = 0U;
    bool inited_ = false;
};

} // namespace dev
