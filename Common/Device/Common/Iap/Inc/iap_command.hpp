/**
 * @file    iap_command.hpp
 * @brief   0E 命令对象注册表（docs/②架构契约/①架构与总规划.md §4.15.3，裁决 #27）
 *
 * 可替换点②从「Session 成员函数指针表」升级为「命令集」：命令可独立单测、
 * 可审计（name），加命令 = 加注册项，Session 零改动。命令对象为静态实例
 * （QK 无堆，非 new）。
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace iap {

class Session;

/** @brief 命令对象：一个 0x01..0x07 命令语义 + 元数据。 */
struct Command {
    virtual ~Command() = default;

    /** @brief 执行命令（转发 Session 的公开处理入口）。 */
    virtual err_t execute(Session &s) = 0;

    /** @brief 命令名（审计/日志）。 */
    virtual const char *name() const = 0;

    /** @brief 命令码（0x01..0x07）。 */
    virtual std::uint8_t code() const = 0;
};

/** @brief 静态注册表：cmd ∈ 0x01..0x07；非法返回 nullptr。 */
const Command *command(std::uint8_t cmd);

} // namespace iap
