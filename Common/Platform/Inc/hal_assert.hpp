/**
 * @file    hal_assert.hpp
 * @brief   断言记录与失败处理类：记录位置/计数，失败路径打印后复位
 *
 * 契约（改错静默致现场故障）：① 失败路径先记录、再打日志、再延时、最后复位；
 * ② ISR 只记录（record），不打印不复位；③ 记录存 .noinit，软复位保留现场；
 * ④ 复位前 RTT 未初始化时写 RTT 无副作用。
 * 详见 docs/02_HAL_BSP接口设计.md §9.2
 */

#pragma once

#include <cstdint>

namespace hal {

/** @brief 断言记录（最近一次位置 + 累计次数）。 */
struct AssertInfo {
    const char *file;   /**< 断言位置文件名 */
    std::uint16_t line; /**< 断言位置行号 */
    std::uint32_t count; /**< 累计断言次数（快照） */
};

/** @brief 断言服务：失败打印+复位，ISR 路径只记录。 */
class Assert final {
public:
    /** @brief 任务上下文断言失败：记录 + 错误日志 + 延时 + 复位，不返回。 */
    static void fail(const char *file, std::uint16_t line);

    /** @brief ISR 上下文断言失败：只记录计数与位置，不打印不复位。 */
    static void record(const char *file, std::uint16_t line);

    /** @brief 最近一次断言信息；从未断言时 file 为 nullptr。 */
    static const AssertInfo *last();

    /** @brief 累计断言次数。 */
    static std::uint32_t count();
};

} // namespace hal

/* 断言宏（C++ 调用点展开；C 编译单元请直接调用 hal::Assert::record/fail 的 C 包装）
   说明：宏体只含类静态调用，需在包含本头文件的 C++ 源中使用。 */
#ifndef PL_ASSERT_ENABLE
#define PL_ASSERT_ENABLE (1)
#endif

#if PL_ASSERT_ENABLE
#define PL_ASSERT(expr) \
    do { if (!(expr)) { hal::Assert::fail(__FILE__, (std::uint16_t)__LINE__); } } while (0)
#define PL_ASSERT_ISR(expr) \
    do { if (!(expr)) { hal::Assert::record(__FILE__, (std::uint16_t)__LINE__); } } while (0)
#define PL_ASSERT_MSG(expr, msg) \
    do { if (!(expr)) { (void)(msg); hal::Assert::fail(__FILE__, (std::uint16_t)__LINE__); } } while (0)
#else
#define PL_ASSERT(expr) ((void)0)
#define PL_ASSERT_ISR(expr) ((void)0)
#define PL_ASSERT_MSG(expr, msg) ((void)0)
#endif
