/**
 * @file    dev_test_key.hpp
 * @brief   三个测试键：读取 + 去抖（M9-c 类化落地）
 *
 * 契约：① 按键低有效，硬件 10k 上拉 + 100nF，软件去抖 10~20ms；
 * ② 按网络名对脚：TESTKEY1=PE6、TESTKEY2=PB9、TESTKEY3=PB8（与丝印
 * TEST3/TEST2/TEST1 反序）；③ poll 由周期上下文驱动（测试命令语义等协议
 * 一并评审，docs/②架构契约/①架构与总规划.md §5）。
 * 详见 docs/②架构契约/②接口契约.md §3.11
 */

#pragma once

#include <cstdint>

namespace dev
{

/** @brief 三个测试键（单例）。 */
class TestKey final
{
  public:
    /** @brief 键位（与网络名同序：TESTKEY1/2/3）。 */
    enum class Key : std::uint8_t
    {
        Key1 = 0U,
        Key2,
        Key3
    };

    static TestKey &instance();

    /** @brief hw_dev initcall：三键 GPIO 输入上拉配置。 */
    static void init_driver();

    /** @brief 去抖状态机推进（周期上下文）。 */
    void poll();

    /** @brief 按键当前是否按下（去抖后）。 */
    bool pressed(Key key) const;

  private:
    TestKey() = default;

    std::uint8_t stable_ = 0U;
    std::uint8_t pending_ = 0U;
    std::uint8_t ticks_ = 0U;
};

} // namespace dev
