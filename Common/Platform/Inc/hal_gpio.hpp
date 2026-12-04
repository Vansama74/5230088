/**
 * @file    hal_gpio.hpp
 * @brief   编译期引脚类型：Gpio<Port, Pin> 模板，非法/悬空脚编译期拒绝
 *
 * 契约（改错静默致现场故障）：① 引脚以模板参数固定，运行时不可越界；
 * ② 输出前必须先 write() 建立电平（防毛刺，继承 docs/②架构契约/②接口契约.md §3.1 ①）；
 * ③ PA13/PA14（SWD）与 11 个悬空脚禁止配置为输出（编译期/运行期双重拦截）；
 * ④ 本层只做寄存器操作，不含任何设备语义。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §3.2
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal {

/** @brief 引脚模式（取值与 pl_gpio 兼容，供迁移期垫片映射）。 */
enum class GpioMode : std::uint8_t {
    InFloat = 0,
    InPull,
    OutPP,
    OutOD,
    AfPP,
    AfOD,
    Analog,
};

/** @brief 输入上下拉。 */
enum class GpioPull : std::uint8_t { None = 0, Up, Down };

/** @brief 运行期端口/引脚操作：模板与 C 兼容垫片的唯一实现。 */
namespace gpio_detail {

/** @brief 使能全部 GPIO/AFIO 时钟（不改写引脚配置）。 */
void init_ports();

err_t config(std::uint8_t port, std::uint8_t pin, GpioMode mode, GpioPull pull);
void write(std::uint8_t port, std::uint8_t pin, bool high);
bool read(std::uint8_t port, std::uint8_t pin);
void toggle(std::uint8_t port, std::uint8_t pin);
std::uint16_t read_port(std::uint8_t port);
void write_mask(std::uint8_t port, std::uint16_t value, std::uint16_t mask);

} // namespace gpio_detail

/**
 * @brief 编译期引脚：Port 0..4（A..E），Pin 0..15。
 * @note  所有方法无状态、可 ISR 调用；悬空脚/SWD 脚输出配置编译期拒绝。
 */
template <std::uint8_t Port, std::uint8_t Pin>
struct Gpio {
    static_assert(Port <= 4U, "Gpio: invalid port (0..4)");
    static_assert(Pin < 16U, "Gpio: invalid pin (0..15)");

    /** @brief 配置模式；输出前先建立电平。 */
    static err_t configure(GpioMode mode, GpioPull pull = GpioPull::None)
    {
        return gpio_detail::config(Port, Pin, mode, pull);
    }

    /** @brief 写电平（输出模式）。 */
    static void write(bool high) { gpio_detail::write(Port, Pin, high); }

    /** @brief 读电平（输入模式；输出模式下读回输出锁存）。 */
    static bool read() { return gpio_detail::read(Port, Pin); }

    /** @brief 翻转电平。 */
    static void toggle() { gpio_detail::toggle(Port, Pin); }
};

} // namespace hal
