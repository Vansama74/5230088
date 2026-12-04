/**
 * @file    flash_map.h
 * @brief   Flash 分区与 RAM 容量的唯一真源，供链接脚本预处理与 C 代码共享
 *
 * 契约（改错静默致现场故障）：① 分区不得重叠、不得越过 0x000F_7FFF；
 * ② 可执行区必须整体位于零等待区；③ 只定义地址与尺寸，不定义变量；
 * ④ 改动后必须重新生成三个 .ld 并对三个 target 全量重链。
 * 注意：常量不带 U 后缀，因为本文件会被 -E 预处理进 .ld，ld 不认 C 后缀。
 * 架构：所有 Flash 地址为 0x0000_0000 系（Code Flash 主映射，复位 PC=0；
 * 0x0800_0000 系为 alias region，禁止用于链接/跳转，与 WCH EVT 官方一致）。
 * 详见 docs/②架构契约/③Flash分区与Bootloader.md §3、docs/③工程历史/①工程规范与构建.md（附录卷 II） §1.5
 */

#pragma once

/* 物理参数：992KB CodeFlash、4KB 扇区、256B 页；200KB 零等待 SRAM */
#define FLASH_BASE              (0x00000000)
#define FLASH_TOTAL_SIZE        (992 * 1024)
#define FLASH_END               (FLASH_BASE + FLASH_TOTAL_SIZE)
#define FLASH_ZERO_WAIT_END     (0x00080000)    /* 低 512KB 零等待区上界，边界待实测 */
#define FLASH_SECTOR_SIZE       (4096)
#define FLASH_PAGE_SIZE         (256)

#define RAM_BASE                (0x20000000)
#define RAM_SIZE                (200 * 1024)
#define RAM_END                 (RAM_BASE + RAM_SIZE)

/* 分区基址与尺寸；RESERVE 只登记，不进入任何目标的可执行段 */
#define BOOT_BASE               (0x00000000)
#define BOOT_SIZE               (32 * 1024)
#define BOOTMETA_BASE           (0x00008000)
#define BOOTMETA_SIZE           (8 * 1024)
#define PARAM_BASE              (0x0000A000)
#define PARAM_SIZE              (8 * 1024)
#define RECOVERY_BASE           (0x0000C000)
#define RECOVERY_SIZE           (160 * 1024)
#define APP_BASE                (0x00034000)
#define APP_SIZE                (256 * 1024)
#define STAGING_BASE            (0x00074000)
#define STAGING_SIZE            (256 * 1024)
#define GOLDEN_BASE             (0x000B4000)
#define GOLDEN_SIZE             (256 * 1024)
#define RESERVE_BASE            (0x000F4000)
#define RESERVE_SIZE            (16 * 1024)
