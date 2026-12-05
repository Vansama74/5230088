/**
 * @file    dev_dip_switch.hpp
 * @brief   4 位拨码对象：上拉输入初始化与整端口读取（C++ 类接口）
 *
 * 契约（改错静默致现场故障）：① 只读、无写接口；② 开关 ON 端接 GND，取反后 ON=1；
 * ③ 不去抖（RC 硬件滤波），运行中拨动下一次读取即反映；④ 单例，禁止复制。
 * 详见 docs/②架构契约/②接口契约.md（附录卷 II） §4.2、docs/②架构契约/②接口契约.md §3.3
 */

#pragma once

#include <cstdint>

/* 拨码模式上限（4 位）：预处理器条件使用（app_net_test/app_uart_test 的
   编译期 mode override 判定），必须保留为宏而非 constexpr。 */
#define DEV_DIPSWITCH_MODE_MAX (15U)

namespace dev {

/** @brief 4 位拨码（PE5..PE2 = SWITCH1..4）。 */
class DipSwitch final {
public:
    /** @brief 单例（静态存储，零初始化）。 */
    static DipSwitch &instance();

    /** @brief hw_dev initcall：四位上拉输入（幂等）。 */
    static void init_driver();

    /** @brief 读取当前模式：bit3=位1(SWITCH1) … bit0=位4(SWITCH4)，ON=1。 */
    std::uint8_t mode() const;

private:
    DipSwitch() = default;
};

} // namespace dev
