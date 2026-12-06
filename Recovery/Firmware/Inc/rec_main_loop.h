/**
 * @file    rec_main_loop.h
 * @brief   Recovery 主循环类（M9-d：docs/②架构契约/①架构与总规划.md §6 M9-d）
 *
 * 职责：主循环状态机——Net poll/Eth 链路/iap poll/喂狗 + STAT/RUN LED + 60s
 * 等待语义（docs/②架构契约/③Flash分区与Bootloader.md §7.2）。原 rec_main.cpp
 * 内联 40 行状态机类化收编。
 */

#pragma once

#include <cstdint>

namespace rec {

/** @brief Recovery 主循环（永不返回）。 */
class MainLoop final {
public:
    static MainLoop &instance();

    /** @brief 运行主循环（IWDG 已启动后调用；永不返回）。 */
    void run();

private:
    MainLoop() = default;

    void poll_led_run();

    std::uint32_t run_last_ms_ = 0U;
    bool link_up_ = false; /**< 链路状态镜像：变化时同步 svc::Net::set_link（§4.1 约束⑧） */
    std::uint32_t run_rx_seen_ = 0U;
    bool run_blink_ = false;
    bool run_on_ = true;
};

} // namespace rec
