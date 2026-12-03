/**
 * @file    pl_log.h
 * @brief   分级日志：级别裁剪、单条 ≤96 字节、通道按 PL_LOG_SINK 切换
 *
 * 契约（改错静默致现场故障）：① 通道满时丢弃整条并累加 dropped，不阻塞；
 * ② 只支持 %d %u %x %s %c，不支持浮点；③ ISR 内不得调用 pl_log，只用 pl_log_isr；
 * ④ 本模块不得在 pl_uart / pl_flash 临界区内调用。
 * 详见 docs/02_HAL_BSP接口设计.md §9.1、docs/03_编码与注释规范.md §7
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

typedef enum {
    PL_LOG_NONE = 0,    /**< 关闭 */
    PL_LOG_ERR = 1,     /**< 硬件错误、校验失败、状态机非法 */
    PL_LOG_WARN = 2,    /**< 重试、降级、链路断开 */
    PL_LOG_INFO = 3,    /**< 启动、版本、链路建立、升级阶段 */
    PL_LOG_DBG = 4      /**< 调试细节 */
} pl_log_level_t;

#define PL_LOG_BUF_SIZE     (96U)   /**< 单条格式化缓冲，含结尾 NUL */

/** @brief 初始化日志后端；按 PL_LOG_SINK 确保 pl_uart/pl_rtt 已初始化；幂等。 */
void pl_log_init(void);

/**
 * @brief  输出一条分级日志。
 * @param  lvl  级别；高于编译期 PL_LOG_LEVEL 时直接返回。
 * @param  tag  模块标签，≤8 字符，小写。
 * @param  fmt  格式串，只支持 %d %u %x %s %c。
 * @note   非阻塞；通道无空间时整条丢弃。
 */
void pl_log(pl_log_level_t lvl, const char *tag, const char *fmt, ...);

/**
 * @brief  ISR 专用事件日志：sink 含 RTT 时直写 RTT，含 UART 时入环待 pl_log_poll 输出。
 * @param  tag_id  模块编号 0..255，输出为两位十六进制。
 * @param  v1      事件参数 1。
 * @param  v2      事件参数 2。
 * @note   无 printf 格式化；每次中断最多 1 条。
 */
void pl_log_isr(uint8_t tag_id, uint32_t v1, uint32_t v2);

/** @brief 主循环调用：出环把 ISR 事件经 UART 通道输出；sink 不含 UART 时为空操作。 */
void pl_log_poll(void);

/** @brief 设置运行期级别；高于该级别的日志被丢弃。 */
void pl_log_set_level(pl_log_level_t lvl);

/** @brief 返回运行期级别。 */
pl_log_level_t pl_log_get_level(void);

/** @brief 返回因通道满或级别过滤而丢弃的条数。 */
uint32_t pl_log_dropped(void);

#ifdef __cplusplus
}
#endif
