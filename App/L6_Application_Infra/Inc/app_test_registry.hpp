/**
 * @file    app_test_registry.hpp
 * @brief   测试 app 编译期开关与注册表：条目类型、自注册宏、段范围视图与业务驱动类
 *
 * 机制（契约册 §5.8/§5.8.1）：测试 app 以「编译即注册」形态存在——每个 app 文件内
 * 放一个描述符（APP_TEST_REGISTER），链接器按 .test_app 段聚合成表；业务只依赖
 * 本头的驱动类（NetTestDriver/UartTestDriver），app 存在与否由段内容决定。
 * 刻意 seam：条目为链接段要求的 POD 结构、注册宏与 .hw_initcall 同构——非 C 内脏。
 * 排除/添加 = 各 target 的 excludeList 条目（srcDirs 扫描区），改完 reload 构建。
 * 详见 docs/②架构契约/②接口契约.md §5.8、§5.8.1
 */

#pragma once

#include <cstdint>
#include <type_traits>

#include "ao_events.hpp"

namespace app
{

/** @brief 测试 app 描述符：每个 app 文件一份，落 .test_app 段（链接期聚合）。 */
struct TestAppEntry
{
    const char *name;                    /**< 日志标识（≤8 字符） */
    TestKind kind;                       /**< 归属测试类型：NetTcp/NetUdp/Uart */
    void (*init)(void);                  /**< 可空 */
    void (*set_mode)(std::uint8_t mode); /**< 可空；mode 为拨码原始位图（§5.3 约束⑦） */
    void (*stop)(void);                  /**< 可空 */
    void (*poll)(void);                  /**< 可空；NetAO/TestAO 10ms 节拍调用 */
    void (*on_rx)(void);                 /**< 可空；仅 Uart 类 */
};

/* 链接段 POD 断言（契约 §0.10 #5）：条目为链接器聚合数据，必须平凡可复制 */
static_assert(std::is_trivially_copyable<TestAppEntry>::value, "TestAppEntry must be trivially copyable");
static_assert(std::is_standard_layout<TestAppEntry>::value, "TestAppEntry must be standard layout");

/** @brief 自注册宏：在 app 文件内展开为段内静态描述符（链接段 seam，与 initcall 同构）。 */
#define APP_TEST_REGISTER(_name, _kind, ...)                                       \
    static const ::app::TestAppEntry s_test_app_##_name                           \
        __attribute__((used, section(".test_app"))) = {#_name, _kind, __VA_ARGS__};

/** @brief .test_app 段的 C++ 范围视图（支持范围 for；驱动实现于 app_test_registry.cpp）。 */
class TestApps final
{
  public:
    const TestAppEntry *begin() const;
    const TestAppEntry *end() const;
};

/** @brief 网口测试驱动（NetAO 调用；kind 匹配的条目 set_mode，其余 stop）。 */
class NetTestDriver final
{
  public:
    static void set_mode(TestKind kind);
    static void stop(void);
    static void poll(void);
};

/** @brief 串口测试驱动（TestAO 调用；init 经 sw_initcall 常驻登记保持时机）。 */
class UartTestDriver final
{
  public:
    static void init(void);
    static void set_mode(std::uint8_t mode);
    static void stop(void);
    static void poll(void);
    static void on_rx(void);
};

} // namespace app

/* ---- 编译期开关（预处理器语义，用于 #if——合法例外，契约 §5.8.1 ③） ---- */

/**
 * @brief 网口测试 mode 来源覆盖：0xFF = 直读拨码（默认）；0..15 = 编译期强制该 mode。
 * @note  只影响测试 app，不属于板级硬件参数；量产构建保持 0xFF。
 */
#ifndef APP_NET_TEST_MODE_OVERRIDE
#define APP_NET_TEST_MODE_OVERRIDE (0xFFU)
#endif

/**
 * @brief 网口压测场景选择：0 = 正常 10ms 计数测试（默认）；1..5 = 压测场景。
 * @note  非 0 时忽略拨码与 MODE_OVERRIDE，按场景固定启动对应服务；压测构建产物
 *        不得作为出厂固件。
 */
#ifndef APP_NET_TEST_BENCH
#define APP_NET_TEST_BENCH (0U)
#endif

/**
 * @brief 串口测试 mode 来源覆盖：0xFF = 直读拨码（默认）；0..15 = 编译期强制该 mode。
 */
#ifndef APP_UART_TEST_MODE_OVERRIDE
#define APP_UART_TEST_MODE_OVERRIDE (0xFFU)
#endif

#if (APP_NET_TEST_MODE_OVERRIDE) > (0xFFU)
#error "APP_NET_TEST_MODE_OVERRIDE must be 0..0xFF (0xFF = dip)"
#endif
#if (APP_NET_TEST_BENCH) > (5U)
#error "APP_NET_TEST_BENCH must be 0..5"
#endif
#if (APP_UART_TEST_MODE_OVERRIDE) > (0xFFU)
#error "APP_UART_TEST_MODE_OVERRIDE must be 0..0xFF (0xFF = dip)"
#endif
