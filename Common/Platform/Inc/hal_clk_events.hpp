/**
 * @file    hal_clk_events.hpp
 * @brief   时钟事件位与位掩码包装类型（轻量头，零 err 依赖——ao_events.hpp 等事件载荷头可安全引入）
 *
 * 契约（docs/②架构契约/②接口契约.md §1.4/§2.12）：ClkEvent 位可组合；
 * ClkEvents 为位掩码包装类型，与 ClkEvent/整型显式互转，调用方不做
 * static_cast 往返。本头由 hal_hse_monitor.hpp 引入（HseMonitor::service/
 * events_take 返回 ClkEvents），亦被 ao_events.hpp 直接引入（EvtClk.events）。
 */

#pragma once

#include <cstdint>

namespace hal
{

/** @brief 时钟事件位（service() 返回 / events_take() 取走，可组合）。 */
enum class ClkEvent : std::uint32_t
{
    HseLost = 0x1U,      /**< 进入失效态（或启动兜底后首次上报） */
    HseRecovered = 0x2U, /**< 恢复并回到 HSE-PLL 200MHz */
    ClkChanged = 0x4U,   /**< 实际频率/时钟树发生变化 */
    CssTriggered = 0x8U, /**< CSS 硬件兜底触发（NMI 上报计数） */
};

/** @brief ClkEvent 位掩码包装类型：可组合、按位测试，与 ClkEvent/整型显式互转。 */
class ClkEvents final
{
  public:
    constexpr ClkEvents() = default;
    constexpr explicit ClkEvents(std::uint32_t bits) : bits_(bits)
    {
    }
    constexpr explicit ClkEvents(ClkEvent e) : bits_(static_cast<std::uint32_t>(e))
    {
    }

    /** @brief 位值（显式取整型）。 */
    constexpr std::uint32_t bits() const
    {
        return bits_;
    }

    /** @brief 是否含指定事件位。 */
    constexpr bool test(ClkEvent e) const
    {
        return (bits_ & static_cast<std::uint32_t>(e)) != 0U;
    }

    /** @brief 是否有任一事件位。 */
    constexpr bool any() const
    {
        return bits_ != 0U;
    }

    constexpr ClkEvents operator|(ClkEvents o) const
    {
        return ClkEvents(bits_ | o.bits_);
    }
    constexpr ClkEvents operator|(ClkEvent e) const
    {
        return ClkEvents(bits_ | static_cast<std::uint32_t>(e));
    }
    constexpr ClkEvents &operator|=(ClkEvents o)
    {
        bits_ |= o.bits_;
        return *this;
    }
    constexpr ClkEvents &operator|=(ClkEvent e)
    {
        bits_ |= static_cast<std::uint32_t>(e);
        return *this;
    }
    constexpr ClkEvents operator&(ClkEvents o) const
    {
        return ClkEvents(bits_ & o.bits_);
    }
    constexpr ClkEvents operator&(ClkEvent e) const
    {
        return ClkEvents(bits_ & static_cast<std::uint32_t>(e));
    }
    constexpr ClkEvents operator~() const
    {
        return ClkEvents(~bits_);
    }

    constexpr bool operator==(ClkEvents o) const
    {
        return bits_ == o.bits_;
    }
    constexpr bool operator!=(ClkEvents o) const
    {
        return bits_ != o.bits_;
    }

  private:
    std::uint32_t bits_{0U};
};

constexpr ClkEvents operator|(ClkEvent a, ClkEvent b)
{
    return ClkEvents(a) | b;
}

} // namespace hal
