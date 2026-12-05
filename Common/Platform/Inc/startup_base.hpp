/**
 * @file    startup_base.hpp
 * @brief   三工程启动骨架（Template Method，docs/②架构契约/①架构与总规划.md §4.15.2）
 *
 * 骨架顺序（顺序即契约，docs/②架构契约/②接口契约.md §1.0）：
 *   pl_sys_init → Tick → 首启喂狗 → gpio → hw initcall → 横幅 →
 *   Fault::report_on_boot → CRC 自检 → do_bringup() → do_role()（永不返回）。
 */

#pragma once

namespace common {

/** @brief 启动骨架：派生类只填空 do_bringup/do_role。 */
class StartupBase {
public:
    /** @brief 全链路启动，永不返回（do_role 内部收尾）。 */
    void run();

    StartupBase(StartupBase &&) = delete;
    StartupBase(const StartupBase &) = delete;
    StartupBase &operator=(StartupBase &&) = delete;
    StartupBase &operator=(const StartupBase &) = delete;

protected:
    StartupBase() = default;
    ~StartupBase() = default;

    /** @brief 网口/外设 bring-up 子步（Boot 为空）。 */
    virtual void do_bringup() = 0;

    /** @brief 角色收尾：决策/主循环/调度器，永不返回。 */
    virtual void do_role() = 0;
};

} // namespace common
