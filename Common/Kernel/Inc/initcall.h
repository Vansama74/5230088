/**
 * @file    initcall.h
 * @brief   自注册初始化表：hw（RTOS 前）与 sw（RTOS 后）双段，按层分序号
 *
 * 契约（改错静默致现场故障）：① 注册函数签名固定 void fn(void)，不得阻塞；
 * ② 初始化必须幂等，重复调用返回成功后不再配置硬件；
 * ③ 同层内不保证链接顺序，被依赖模块由使用者内部先初始化。
 *
 * 运行序（docs/②架构契约/①架构与总规划.md §3.1（原 docs/01 §8.2）：hw 段在 main() 内、调度器启动前由
 * initcall_run(__hw_initcall_start, __hw_initcall_end) 执行；
 * sw 段在 init_task 内（调度器已运行）执行。boot/recovery 保持裸机，
 * sw 段宏存在但无注册者（链接脚本段保留为空，无害）。
 * 详见 docs/②架构契约/②接口契约.md §0.5、docs/③工程历史/①工程规范与构建.md（附录卷 II） §3
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*initcall_fn_t)(void);

typedef struct {
    initcall_fn_t fn;       /**< 初始化函数，非 NULL */
    const char *name;       /**< 符号名，仅用于调试与 .map 核对 */
} initcall_entry_t;

#define INITCALL_ENTRY(lvl, fn)                                                       \
    static const initcall_entry_t __attribute__((used, section(".hw_initcall." #lvl))) \
        __hw_initcall_##lvl##_##fn = {(initcall_fn_t)(fn), #fn}

#define hw_pre_initcall(fn)     INITCALL_ENTRY(0, fn)   /**< hw_pre：时钟、GPIO */
#define hw_pl_initcall(fn)      INITCALL_ENTRY(1, fn)   /**< hw_pl：Platform 外设 */
#define hw_dev_initcall(fn)     INITCALL_ENTRY(2, fn)   /**< hw_dev：Device */
#define hw_post_initcall(fn)    INITCALL_ENTRY(3, fn)   /**< hw_post：依赖 Device 的收尾 */

#define SW_INITCALL_ENTRY(lvl, fn)                                                    \
    static const initcall_entry_t __attribute__((used, section(".sw_initcall." #lvl))) \
        __sw_initcall_##lvl##_##fn = {(initcall_fn_t)(fn), #fn}

#define sw_pre_initcall(fn)     SW_INITCALL_ENTRY(0, fn)   /**< sw_pre：内核级 RTOS 前序 */
#define sw_pl_initcall(fn)      SW_INITCALL_ENTRY(1, fn)   /**< sw_pl：Platform RTOS 化收尾 */
#define sw_dev_initcall(fn)     SW_INITCALL_ENTRY(2, fn)   /**< sw_dev：Device RTOS 化收尾 */
#define sw_app_initcall(fn)     SW_INITCALL_ENTRY(3, fn)   /**< sw_app：Application */
#define sw_post_initcall(fn)    SW_INITCALL_ENTRY(4, fn)   /**< sw_post：依赖 sw_app 的收尾 */

extern const initcall_entry_t __hw_initcall_start[];
extern const initcall_entry_t __hw_initcall_end[];
extern const initcall_entry_t __sw_initcall_start[];
extern const initcall_entry_t __sw_initcall_end[];

/**
 * @brief  顺序执行 [start, end) 区间内的初始化函数。
 * @param  start  区间首地址，非 NULL。
 * @param  end    区间尾地址（不含），start ≤ end。
 * @note   单个函数返回后继续执行下一个；空区间立即返回。
 */
void initcall_run(const initcall_entry_t *start, const initcall_entry_t *end);

#ifdef __cplusplus
}
#endif
