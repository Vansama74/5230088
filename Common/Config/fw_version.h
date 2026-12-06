/**
 * @file    fw_version.h
 * @brief   固件版本与产品编码，编入 .rodata，不参与 OTA CRC
 *
 * 契约（改错静默致现场故障）：① 版本号只在此处修改；
 * ② 字符串长度 ≤ 15 字符，写入 BOOTMETA 时 NUL 填充；
 * ③ 版本号不参与 CRC 计算，只作标识。
 * 详见 docs/②架构契约/③Flash分区与Bootloader.md §10.1、docs/②架构契约/④远程升级协议.md §10.2
 */

#pragma once

#define FW_VERSION_MAJOR (0U)
#define FW_VERSION_MINOR (1U)
#define FW_VERSION_PATCH (1U)

#define FW_VERSION_STR "0.1.1"
#define FW_VERSION     FW_VERSION_STR
#define PRODUCT_CODE   "5230088"

#ifdef __cplusplus
/* 版本串 ≤15 字符（写 BOOTMETA 时 NUL 填充，本文件头契约②），编译期兜底 */
static_assert(sizeof(FW_VERSION_STR) <= 16U, "版本串 ≤15 字符");
#endif
