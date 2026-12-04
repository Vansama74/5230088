/**
 * @file    dev_testkey.h
 * @brief   三个测试键对象（框架占位：不读引脚、不注册事件）
 *
 * 契约（改错静默致现场故障）：① 当前仅框架，init_driver() 为空桩；
 * ② 按键低有效，硬件 10k 上拉 + 100nF，软件去抖 10~20ms；③ 按网络名对脚：
 * TESTKEY1=PE6、TESTKEY2=PB9、TESTKEY3=PB8（与丝印 TEST3/TEST2/TEST1 反序）。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §4.3、docs/②架构契约/②接口契约.md §3.4
 */

#pragma once

#include <cstdint>

namespace dev {

/** @brief 三个测试键（单例；实现前只提供查询接口）。 */
class TestKey final {
public:
    /** @brief 单例（静态存储）。 */
    static TestKey &instance();

    /** @brief hw_dev initcall：占位空桩。 */
    static void init_driver();

    /** @brief 按键当前是否按下（去抖后）；未实现时恒 false。key 0..2。 */
    bool pressed(std::uint8_t key) const;

private:
    TestKey() = default;
};

} // namespace dev
