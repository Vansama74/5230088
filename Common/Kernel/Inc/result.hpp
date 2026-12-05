/**
 * @file    result.hpp
 * @brief   Result<T, Err> 值类型（docs/②架构契约/①架构与总规划.md §4.15.5 ⑥）
 *
 * QK 无堆下的栈上值类型：成功携带 T（默认 void），失败携带错误码。
 * 渐进迁移口径（2026-12-05）：类型先落地，存量 err_t 接口维持兼容
 * （err_t ↔ Result 显式转换）；新增模块与 M9 批次接口优先使用本类型。
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace kernel {

/** @brief 结果值类型：T=默认 void（成功无值）；Err=err_t。 */
template <typename T = void, typename Err = err_t>
struct Result {
    bool ok = false;
    T value{};
    Err error{};

    /** @brief 成功构造。 */
    static Result success(T v = {})
    {
        return Result{true, v, {}};
    }

    /** @brief 失败构造。 */
    static Result fail(Err e)
    {
        return Result{false, {}, e};
    }

    /** @brief bool 语境：成功判定。 */
    explicit operator bool() const
    {
        return ok;
    }
};

/** @brief void 特化：成功无值。 */
template <typename Err>
struct Result<void, Err> {
    bool ok = false;
    Err error{};

    static Result success()
    {
        return Result{true, {}};
    }

    static Result fail(Err e)
    {
        return Result{false, e};
    }

    explicit operator bool() const
    {
        return ok;
    }
};

} // namespace kernel
