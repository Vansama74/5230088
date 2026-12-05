/**
 * @file    app_qp.h
 * @brief   QP/QK 框架初始化入口（app_qp.cpp，C 链接）
 */

#pragma once

#ifdef __cplusplus
extern "C"
{
#endif

    /** @brief QP/QK 内核与事件框架初始化；main 编排中 hw initcall 之后调用。
 *  QF::init + 事件池 + TIM6 tick（docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §3.5、docs/②架构契约/②接口契约.md（附录卷 II） §1.5）。 */
    void app_qp_init(void);

#ifdef __cplusplus
}
#endif
