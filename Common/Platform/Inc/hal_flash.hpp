/**
 * @file    hal_flash.hpp
 * @brief   内部 Flash 读/4KB 扇区擦除/256B 页编程，带回读校验（C++ 类接口）
 *
 * 契约（改错静默致现场故障）：① 只用 4KB 扇区擦除，禁用 32KB 块擦除；
 * ② 地址限主映射用户区，写入级联地址用 0x0800_0000 别名；
 * ③ 擦写全程关中断；④ 写入前目标区必须已擦除，不做读-改-写；
 * ⑤ 禁止在 ISR 中调用。
 * 详见 docs/②架构契约/②接口契约.md §2.1、docs/②架构契约/③Flash分区与Bootloader.md §2
 */

#pragma once

#include <cstdint>

#include "err_code.h"

/** 扇区，擦除粒度 */
#define PL_FLASH_SECTOR_SIZE (4096U)
/** 页编程粒度 */
#define PL_FLASH_PAGE_SIZE (256U)
/** 用户 Flash 起始（主映射） */
#define PL_FLASH_BASE (0x00000000U)
/** 用户 Flash 结束，不含 */
#define PL_FLASH_END (0x000F8000U)

namespace hal {

/** @brief 内部 Flash（FPEC）编程类：读/擦/页编程/空白判定。 */
class Flash final {
public:
    /** @brief hw_dev initcall：确保 Flash 已上锁；幂等。 */
    static void init();

    /** @brief 返回固定扇区大小 4096。 */
    static std::uint32_t sector_size();

    /** @brief 向下对齐到 4KB 扇区基址。 */
    static std::uint32_t sector_base(std::uint32_t addr);

    /**
     * @brief  内存映射读。
     * @param  addr  源地址，落在 [PL_FLASH_BASE, PL_FLASH_END)。
     * @param  buf   目标缓冲，调用方所有。
     * @param  len   字节数。
     */
    static err_t read(std::uint32_t addr, void *buf, std::uint32_t len);

    /** @brief 擦除单个 4KB 扇区（addr 必须 4KB 对齐），擦后抽样回读校验。 */
    static err_t erase_sector(std::uint32_t addr);

    /** @brief 擦除 [addr, addr+len)，addr/len 都必须 4KB 对齐。 */
    static err_t erase(std::uint32_t addr, std::uint32_t len);

    /**
     * @brief  页编程写（256B 页对齐），逐页 64 字 + 回读校验；目标必须已擦除。
     * @param  addr  页对齐地址。
     * @param  buf   源缓冲。
     * @param  len   字节数（4 的倍数）。
     */
    static err_t write(std::uint32_t addr, const void *buf, std::uint32_t len);

    /** @brief 区域是否全为擦除态（CH32V407 空白 word = 0xE339E339）。 */
    static bool is_blank(std::uint32_t addr, std::uint32_t len);
};

} // namespace hal
