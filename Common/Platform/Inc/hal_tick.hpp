/**
 * @file    hal_tick.hpp
 * @brief   1kHz 硬件节拍对象：毫秒/微秒时间戳、忙等延时与 1ms 回调
 *
 * 契约（改错静默致现场故障）：① 超时判断写成有符号差值，禁止直接比大小；
 * ② 节拍源实例固定 board_pins.h，1ms 中断；③ ISR 只累加时间并调回调；
 * ④ delay_* 只能在中断开启的上下文使用；⑤ 主槽/辅助槽各单槽、幂等：
 * 主槽归 hal::HseMonitor 停振监测，辅助槽归系统级框架挂点（QP QK tick 等）。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II）、docs/②架构契约/②接口契约.md §1.2
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal
{

/** @brief 1ms 周期回调 / 延时委托的签名。 */
using TickCallback = void (*)(void);
using DelayFn = void (*)(std::uint32_t ms);

/** @brief 1kHz 节拍：TIM6 计数、1ms 更新中断。 */
class Tick final
{
  public:
    /** @brief 启动 1kHz 节拍；幂等。 */
    static void init();

    /** @brief 毫秒时间戳（32 位，49.7 天回绕）。 */
    static std::uint32_t ms();

    /** @brief 64 位毫秒时间戳（回绕安全）。 */
    static std::uint64_t ms64();

    /** @brief 微秒时间戳（ms×1000 + TIM6 计数）。 */
    static std::uint32_t us();

    /** @brief 忙等微秒（<1ms 用 TIM6 计数，否则转 delay_ms）。 */
    static void delay_us(std::uint32_t us);

    /** @brief 毫秒延时；注册委托后语义由委托实现（RTOS 让出）。 */
    static void delay_ms(std::uint32_t ms);

    /** @brief 注册毫秒延时委托（RTOS 接入）；单槽覆盖。 */
    static void set_delay_delegate(DelayFn fn);

    /** @brief 注册 1ms 回调（主槽；已有注册者返回 ERR_BUSY）。 */
    static err_t register_1ms(TickCallback cb);

    /** @brief 注册 1ms 辅助回调（辅助槽；系统级框架挂点，如 QP tick）。 */
    static err_t register_1ms_aux(TickCallback cb);

    /** @brief 时钟树变更后按当前 PCLK 重配分频，保持 1kHz；ms 不重置。 */
    static void reconfig();

    /** @brief TIM6 中断入口（供 C 链接 ISR 调用）。 */
    static void on_tick_isr();

  private:
    static volatile std::uint32_t s_ms;
    static volatile std::uint32_t s_ms_hi;
    static TickCallback s_cb;
    static TickCallback s_cb_aux;
    static DelayFn s_delay_delegate;
    static bool s_initialized;
};

} // namespace hal

/* C 边界：lwIP 适配层（svc_net_lwip.cpp）不能包含本头（err_code.h 与 lwIP
   err_t 撞名冲突——lwIP 集成约束，登记为已知限制，git 历史（原 31 册，
   已删除）附录 C C4；禁止手抄函数原型），经此函数取毫秒时基。 */
extern "C" std::uint32_t hal_tick_ms_c(void);
