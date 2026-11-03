/**
 * @file    err_code.h
 * @brief   全工程统一错误码；负数表示错误，正数只表示字节数/条目数
 *
 * 契约（改错静默致现场故障）：① 错误码不得跨层重新编号或合并；
 * ② 底层只返回错误码，不打印、不重试、不重启；③ 0 恒为成功。
 * 详见 docs/02_HAL_BSP接口设计.md §0.1、§9.3
 */

#pragma once

typedef enum {
    ERR_OK = 0,             /**< 成功 */
    ERR_PARAM = -1,         /**< 参数非法：空指针、越界、未对齐 */
    ERR_TIMEOUT = -2,       /**< 超时 */
    ERR_BUSY = -3,          /**< 忙：重复初始化、缓冲满 */
    ERR_IO = -4,            /**< 外设硬件错误 */
    ERR_NOMEM = -5,         /**< 缓冲区不足 */
    ERR_CRC = -6,           /**< 校验失败 */
    ERR_NOT_FOUND = -7,     /**< 记录/帧/设备不存在 */
    ERR_UNSUPPORTED = -8,   /**< 不支持的模式 */
    ERR_STATE = -9,         /**< 状态机不允许 */
    ERR_FLASH = -10,        /**< 擦除/编程失败 */
    ERR_VERIFY = -11        /**< 回读/镜像校验失败 */
} err_t;
