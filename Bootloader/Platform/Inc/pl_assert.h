/**
 * @file    pl_assert.h
 * @brief   编程错误断言：记录位置、ERR 日志、RTT 崩溃现场、按配置复位
 *
 * 契约（改错静默致现场故障）：① 只用于程序员错误，输入校验用 ERR_PARAM；
 * ② ISR 内只用 PL_ASSERT_ISR，只记录不打印不复位；
 * ③ 断言表达式内禁止副作用；④ PL_ASSERT_ENABLE=0 时宏展开为空；
 * ⑤ pl_assert_fail 把现场写 noinit RTT 环，复位后仍可读。
 * 详见 docs/02_HAL_BSP接口设计.md §9.2
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

#include "pl_log.h"

/* 缺省开；board_config.h 或 defineList 可覆盖为 0（Release 口径） */
#ifndef PL_ASSERT_ENABLE
#define PL_ASSERT_ENABLE (1)
#endif

typedef struct {
    const char *file;   /**< 断言位置文件名 */
    uint16_t line;      /**< 断言位置行号 */
    uint32_t count;     /**< 累计断言次数 */
} pl_assert_info_t;

/** @brief 任务上下文断言失败：记录 + PL_LOG_ERR + 复位，不返回。 */
void pl_assert_fail(const char *file, uint16_t line);

/** @brief ISR 上下文断言失败：只记录计数与位置，不打印不复位。 */
void pl_assert_record(const char *file, uint16_t line);

/** @brief 最近一次断言信息；从未断言时 file 为 NULL。 */
const pl_assert_info_t *pl_assert_last(void);

/** @brief 累计断言次数。 */
uint32_t pl_assert_count(void);

#if PL_ASSERT_ENABLE
#define PL_ASSERT(expr) \
    do { if (!(expr)) { pl_assert_fail(__FILE__, (uint16_t)__LINE__); } } while (0)
#define PL_ASSERT_ISR(expr) \
    do { if (!(expr)) { pl_assert_record(__FILE__, (uint16_t)__LINE__); } } while (0)
#define PL_ASSERT_MSG(expr, msg) \
    do { if (!(expr)) { pl_log(PL_LOG_ERR, "assert", "%s", (msg)); \
                        pl_assert_fail(__FILE__, (uint16_t)__LINE__); } } while (0)
#else
#define PL_ASSERT(expr)             ((void)0)
#define PL_ASSERT_ISR(expr)         ((void)0)
#define PL_ASSERT_MSG(expr, msg)    ((void)0)
#endif

#ifdef __cplusplus
}
#endif
