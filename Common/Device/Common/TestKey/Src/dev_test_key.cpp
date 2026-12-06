/**
 * @file    dev_test_key.cpp
 * @brief   dev::TestKey 实现：三键读取 + 去抖；契约见 dev_test_key.hpp
 *
 * M9-c：空桩类化落地。TESTKEY1=PE6、TESTKEY2=PB9、TESTKEY3=PB8
 * （低有效；与丝印反序）。
 */

#include "dev_test_key.hpp"

#include "board_pins.h"
#include "hal_gpio.hpp"
#include "initcall.h"

namespace dev
{
namespace
{

constexpr std::uint8_t k_key_count = 3U;

constexpr std::uint8_t k_ports[k_key_count] = {BOARD_PORT_E, BOARD_PORT_B, BOARD_PORT_B};
constexpr std::uint8_t k_pins[k_key_count] = {6U, 9U, 8U};

} // namespace

TestKey &TestKey::instance()
{
    static TestKey s_instance;

    return s_instance;
}

void TestKey::init_driver()
{
    for (std::uint8_t i = 0U; i < k_key_count; i++)
    {
        (void)hal::gpio_detail::config(k_ports[i], k_pins[i], hal::GpioMode::InPull, hal::GpioPull::Up);
    }
}

void TestKey::poll()
{
    std::uint8_t raw = 0U;

    for (std::uint8_t i = 0U; i < k_key_count; i++)
    {
        if (!hal::gpio_detail::read(k_ports[i], k_pins[i]))
        { /* 低有效 */
            raw |= static_cast<std::uint8_t>(1U << i);
        }
    }

    if (raw != pending_)
    {
        pending_ = raw;
        ticks_ = 0U;
        return;
    }
    if (ticks_ < 2U)
    {
        ticks_++;
    }
    else
    {
        stable_ = pending_;
    }
}

bool TestKey::pressed(Key key) const
{
    const std::uint8_t k = static_cast<std::uint8_t>(key);

    if (k >= k_key_count)
    {
        return false;
    }
    return (stable_ & static_cast<std::uint8_t>(1U << k)) != 0U;
}

} // namespace dev

static void dev_test_key_initcall(void)
{
    dev::TestKey::instance().init_driver();
}

hw_dev_initcall(dev_test_key_initcall);
