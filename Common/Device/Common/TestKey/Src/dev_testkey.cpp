/**
 * @file    dev_testkey.cpp
 * @brief   dev::TestKey 框架占位实现；契约见 dev_testkey.h
 *
 * 当前为空桩：不注册 initcall 硬件初始化之外的任何行为，pressed() 恒 false。
 * 实现时按 docs/②架构契约/②接口契约.md §3.4 补去抖与事件接口。
 */

#include "dev_testkey.h"

namespace dev {

TestKey &TestKey::instance()
{
    static TestKey s_instance;

    return s_instance;
}

void TestKey::init_driver()
{
    /* 占位：引脚与去抖在实现阶段补齐 */
}

bool TestKey::pressed(std::uint8_t key) const
{
    (void)key;

    return false;
}

} // namespace dev
