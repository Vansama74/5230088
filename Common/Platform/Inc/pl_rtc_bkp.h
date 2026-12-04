/**
 * @file    pl_rtc_bkp.h
 * @brief   RTC 备份域寄存器读写（0x06 强制恢复标志 / 未确认启动日志镜像）
 *
 * 契约（改错静默致现场故障）：① 本板 VBAT 接 VCC，备份域**掉电即丢失**，
 * 只跨复位不跨电源周期——强制恢复的权威依据在 BOOTMETA（docs/②架构契约/②接口契约.md §1.7）；
 * ② 只使用 DR0~DR2，与 DATAR1 起连续映射；③ 写前必须 init 完成
 * （pl_rtc_bkp_ready() 为 true）。
 * 详见 docs/②架构契约/②接口契约.md §1.7、docs/②架构契约/③Flash分区与Bootloader.md §6.2
 */

#pragma once

#include "err_code.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 本设计占用的寄存器窗口，不是芯片上限（扩用须评审）。 */
#define PL_RTC_BKP_REG_COUNT (3U)

/** @brief DR0 强制恢复标志值：Bootloader 读到后清 0 并进 Recovery。 */
#define PL_RTC_BKP_DEAD (0x0000DEADU)

/** @brief DR1 未确认启动镜像值（仅日志，不参与回滚判定）。 */
#define PL_RTC_BKP_CODE (0x0000C0DEU)

void  pl_rtc_bkp_init(void);                    /* hw initcall；幂等 */
bool  pl_rtc_bkp_ready(void);                   /* false = 备份域不可写 */
err_t pl_rtc_bkp_write(uint8_t idx, uint32_t val);
err_t pl_rtc_bkp_read(uint8_t idx, uint32_t *val);

#ifdef __cplusplus
}
#endif
