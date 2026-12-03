/**
 * @file    boot.h
 * @brief   boot 目标对外接口：启动决策、安装/回滚与跳转（本阶段只有跳转桩）
 *
 * 契约（改错静默致现场故障）：① 跳转前必须完成 docs/05 §6.4 的前置检查；
 * ② 跳转后不返回；③ 本模块不得引用 Recovery 与 Application。
 * 详见 docs/05_Flash分区与Bootloader.md §6
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/**
 * @brief  跳转到 App 入口。
 * @param  entry  App 镜像首地址，通常为 APP_BASE。
 * @note   骨架阶段为桩：只打印并停机，真实跳转见 docs/05 §6.4。
 */
void boot_jump_to_app(uint32_t entry);

#ifdef __cplusplus
}
#endif
