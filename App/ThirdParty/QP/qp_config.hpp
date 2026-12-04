/**
 * @file    qp_config.hpp
 * @brief   QP/C++ 8.1.6 工程配置（本项目 App 工程；Bootloader/Recovery 不引入 QP）
 *
 * 取值依据：docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §3.1、docs/②架构契约/②接口契约.md（附录卷 II） §1.2。
 * 调大任一宏都会增加 RAM/Flash，改动须走设计评审并同步 docs/②架构契约/①架构与总规划.md §4.13（原 docs/09） 预算表。
 */

#pragma once

#include <cstdint>

/* 活动对象数量：5 个 AO（Supervisor/Net/Led/Test/Diag）+ 余量 3 */
#define QF_MAX_ACTIVE           8U

/* tick 速率组：1 组（1ms） */
#define QF_MAX_TICK_RATE        1U

/* 事件池：3 个（16/48/160 B，容量 32/16/8，见 docs/②架构契约/②接口契约.md（附录卷 II） §1.2） */
#define QF_MAX_EPOOL            3U

/* TimeEvent 计数器 32 位（支持长周期定时） */
#define QF_TIMEEVT_CTR_SIZE     4U

/* 发布-订阅：本工程 AO 间为定向投递，不启用 publish/subscribe（省 RAM） */
#define QF_MAX_PUB_SUB_SIG      0U
