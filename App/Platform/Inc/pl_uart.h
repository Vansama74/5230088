/**
 * @file    pl_uart.h
 * @brief   串口统一收发：非阻塞发送环形缓冲 + 接收中断环形缓冲
 *
 * 契约（改错静默致现场故障）：① 发送路径不得忙等数据寄存器；
 * ② pl_uart_write() 空间不足整段拒绝，不部分入队；③ 本模块内部禁止调用 pl_log；
 * ④ 回调在 ISR 上下文执行，只允许写 GPIO 或置标志。
 * 详见 docs/02_HAL_BSP接口设计.md §4.1
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "err_code.h"

typedef enum {
    PL_UART1 = 0,   /**< USART1，日志口，PA9=TX / PA10=RX */
    PL_UART3,       /**< USART3，本阶段未实现 */
    PL_UART7,       /**< USART7，需 AFIO 重映射，本阶段未实现 */
    PL_UART8,       /**< USART8，半双工，本阶段未实现 */
    PL_UART_MAX
} pl_uart_id_t;

typedef enum {
    PL_UART_PARITY_NONE = 0,   /**< 无校验 */
    PL_UART_PARITY_EVEN,       /**< 偶校验 */
    PL_UART_PARITY_ODD         /**< 奇校验 */
} pl_uart_parity_t;

typedef void *pl_uart_handle_t;
typedef void (*pl_uart_dir_fn_t)(bool tx);          /**< ISR 上下文；只写 GPIO */
typedef void (*pl_uart_rx_notify_t)(void *ctx);     /**< ISR 上下文；只置标志/释放信号量 */

typedef struct {
    uint32_t baud;          /**< 波特率，bps，1200..4000000 */
    uint8_t data_bits;      /**< 数据位，固定 8 */
    pl_uart_parity_t parity;/**< 校验方式 */
    uint8_t stop_bits;      /**< 停止位，1 或 2 */
    bool remap;             /**< USART7 必须 true；UART1 必须 false */
    bool half_duplex;       /**< USART8 true；本阶段未实现 */
} pl_uart_cfg_t;

/** @brief 取串口句柄；未实现的实例返回 NULL。 */
pl_uart_handle_t pl_uart_get(pl_uart_id_t id);

/** @brief 按 Config 默认参数初始化 USART1；幂等。 */
void pl_uart_init(void);

/**
 * @brief  重配一路串口。
 * @param  id   串口实例。
 * @param  cfg  配置，非 NULL；data_bits 必须为 8。
 * @return ERR_OK；参数非法 ERR_PARAM；未实现实例 ERR_UNSUPPORTED。
 */
err_t pl_uart_setup(pl_uart_id_t id, const pl_uart_cfg_t *cfg);

/** @brief 注册发送方向回调（半双工 DE 控制）；本阶段仅保存。 */
err_t pl_uart_set_dir_cb(pl_uart_handle_t h, pl_uart_dir_fn_t cb);

/** @brief 注册接收通知回调；本阶段仅保存。 */
err_t pl_uart_set_rx_notify(pl_uart_handle_t h, pl_uart_rx_notify_t cb, void *ctx);

/**
 * @brief  非阻塞发送：整段拷入 TX 环形缓冲后立即返回；不可在 ISR 中调用。
 * @param  h    串口句柄。
 * @param  buf  待发送缓冲，调用方所有。
 * @param  len  字节数，0 直接返回 ERR_OK。
 * @return ERR_OK；空间不足 ERR_BUSY（不部分入队）。
 */
err_t pl_uart_write(pl_uart_handle_t h, const void *buf, uint32_t len);

/**
 * @brief  等待 TX 缓冲有空间后发送；只允许非实时路径使用。
 * @param  h           串口句柄。
 * @param  buf         待发送缓冲。
 * @param  len         字节数。
 * @param  timeout_ms  超时，0 表示不等待。
 * @return ERR_OK / ERR_TIMEOUT / ERR_BUSY（整段仍放不下）。
 */
err_t pl_uart_write_wait(pl_uart_handle_t h, const void *buf, uint32_t len, uint32_t timeout_ms);

/** @brief TX 环形缓冲剩余可写字节数。 */
uint32_t pl_uart_tx_free(pl_uart_handle_t h);

/**
 * @brief  等待发送彻底完成（含移位寄存器）。
 * @param  h           串口句柄。
 * @param  timeout_ms  超时毫秒，0 表示不等待。
 * @return ERR_OK / ERR_TIMEOUT。
 */
err_t pl_uart_flush(pl_uart_handle_t h, uint32_t timeout_ms);

/**
 * @brief  从 RX 环形缓冲取数据。
 * @param  h    串口句柄。
 * @param  buf  目标缓冲，长度 ≥ len。
 * @param  len  最多读取字节数。
 * @return ≥0 实际读取字节数；ERR_PARAM / ERR_STATE。
 */
int32_t pl_uart_read(pl_uart_handle_t h, void *buf, uint32_t len);

/** @brief RX 环形缓冲中可读字节数。 */
uint32_t pl_uart_rx_available(pl_uart_handle_t h);

/** @brief 清空 RX 环形缓冲并清溢出计数。 */
err_t pl_uart_rx_flush(pl_uart_handle_t h);

/** @brief 重设波特率；要求 TX 已 flush。 */
err_t pl_uart_set_baud(pl_uart_handle_t h, uint32_t baud);

/** @brief 返回当前配置的波特率；句柄无效返回 0。 */
uint32_t pl_uart_get_baud(pl_uart_handle_t h);

/** @brief 停止发送/接收并使能位清零。 */
err_t pl_uart_stop(pl_uart_handle_t h);
