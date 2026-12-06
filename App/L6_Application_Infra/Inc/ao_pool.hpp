/**
 * @file    ao_pool.hpp
 * @brief   QP 事件池初始化（三尺寸静态池，docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §3.2、docs/②架构契约/②接口契约.md（附录卷 II） §1.2）
 *
 * 契约（改错静默致现场故障）：① 必须在 QF::init() 之后、任何 Q_NEW 之前调用；
 * ② 池存储全部静态 .bss；③ 池满由 QP 返回 nullptr，调用方丢弃计数，绝不阻塞。
 */

#pragma once

#include <cstdint>

namespace ao
{

namespace pool
{

/* 事件池三档尺寸（单一定义：ao_pool.cpp 建池、ao_stats.cpp 归桶、ao_events.hpp 载荷池断言共用） */
constexpr std::uint32_t k_small_evt_size = 16U;
constexpr std::uint32_t k_medium_evt_size = 48U;
constexpr std::uint32_t k_large_evt_size = 160U;

} // namespace pool

/** @brief 初始化 16/48/160 B 三个静态事件池（容量 32/16/8）；幂等。 */
void pool_init();

} // namespace ao
