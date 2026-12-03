/**
 * @file    pl_flash.h
 * @brief   内部 Flash 读/4KB 扇区擦除/256B 页编程，带回读校验
 *
 * 契约（改错静默致现场故障）：① 只用 4KB 扇区擦除，禁用 32KB 块擦除；
 * ② 地址限主映射用户区，禁 0x0800_0000 别名；③ 擦写全程关中断；
 * ④ 写入前目标区必须已擦除，不做读-改-写；⑤ 禁止在 ISR 中调用。
 * 详见 docs/02_HAL_BSP接口设计.md §2.1、docs/05_Flash分区与Bootloader.md §2
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

#include "err_code.h"

#define PL_FLASH_SECTOR_SIZE    (4096U)            /**< 扇区，擦除粒度 */
#define PL_FLASH_PAGE_SIZE      (256U)             /**< 页编程粒度 */
#define PL_FLASH_BASE           (0x00000000U)      /**< 用户 Flash 起始（主映射） */
#define PL_FLASH_END            (0x000F8000U)      /**< 用户 Flash 结束，不含 */

/** @brief 上电初始化：确保 Flash 已上锁；幂等。 */
void pl_flash_init(void);

/** @brief 返回固定扇区大小 4096。 */
uint32_t pl_flash_sector_size(void);

/** @brief 向下对齐到 4KB 扇区基址。 */
uint32_t pl_flash_sector_base(uint32_t addr);

/**
 * @brief  内存映射读。
 * @param  addr  源地址，落在 [PL_FLASH_BASE, PL_FLASH_END)。
 * @param  buf   目标缓冲，调用方所有。
 * @param  len   字节数。
 * @return ERR_OK / ERR_PARAM。
 */
err_t pl_flash_read(uint32_t addr, void *buf, uint32_t len);

/**
 * @brief  擦除一个 4KB 扇区。
 * @param  addr  扇区地址，必须 4KB 对齐。
 * @return ERR_OK / ERR_PARAM / ERR_FLASH / ERR_VERIFY（回读抽样非全 0xFF）。
 */
err_t pl_flash_erase_sector(uint32_t addr);

/**
 * @brief  擦除连续扇区。
 * @param  addr  起始地址，4KB 对齐。
 * @param  len   字节数，4KB 整数倍。
 * @return ERR_OK / ERR_PARAM / ERR_FLASH / ERR_VERIFY。
 */
err_t pl_flash_erase(uint32_t addr, uint32_t len);

/**
 * @brief  按 4 字节对齐写入，逐字回读校验。
 * @param  addr  目标地址，4 字节对齐且已擦除。
 * @param  buf   源缓冲，调用方所有。
 * @param  len   字节数，4 字节对齐。
 * @return ERR_OK / ERR_PARAM / ERR_FLASH / ERR_VERIFY。
 */
err_t pl_flash_write(uint32_t addr, const void *buf, uint32_t len);

/** @brief 判定区域是否全 0xFF；越界返回 false。 */
bool pl_flash_is_blank(uint32_t addr, uint32_t len);

#ifdef __cplusplus
}
#endif
