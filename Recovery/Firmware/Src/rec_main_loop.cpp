/**
 * @file    rec_main_loop.cpp
 * @brief   rec::MainLoop 实现：主循环状态机；契约见 rec_main_loop.h
 *
 * M9-d：rec_main.cpp 内联主循环类化收编（docs/②架构契约/
 * ①架构与总规划.md §6 M9-d）。60s 等待语义见 docs/②架构契约/③Flash分区与Bootloader.md §7.2。
 */

#include "rec_main_loop.h"

#include "board_pins.h"
#include "dev_bootmeta.hpp"
#include "eth_dev.hpp"
#include "flash_map.h"
#include "hal_clock_tree.hpp"
#include "hal_gpio.hpp"
#include "hal_iwdg.hpp"
#include "hal_led_blinker.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "iap_proto.h"
#include "rec_iap.h"
#include "svc_net.hpp"

namespace rec
{
namespace
{

constexpr std::uint32_t k_loop_ms = 1U;
constexpr std::uint32_t k_run_revert_ms = 500U; /* 数据停 500ms 后 RUN 回常亮 */
constexpr std::uint32_t k_wait_04_ms = 60000U;  /* 等待 0x04（docs/②架构契约/③Flash分区与Bootloader.md §7.2） */

} // namespace

MainLoop &MainLoop::instance()
{
    static MainLoop s_instance;

    return s_instance;
}

void MainLoop::run()
{
    /* 60s 等待语义：RECOVERY_REQ/DOWNLOADING 等待 0x04；FAILED/IDLE 且 App
       有效 → 60s 后复位回 App */
    dev_bootmeta_t meta = {};
    (void)dev::BootMeta::instance().read(meta);
    const bool wait_for_04 =
        (meta.update_sta == BOOT_STATE_RECOVERY_REQ) || (meta.update_sta == BOOT_STATE_DOWNLOADING);
    const bool app_valid = (meta.app_size != 0U) && (meta.app_size <= APP_SIZE);
    std::uint32_t deadline_ms = hal::Tick::ms() + k_wait_04_ms;

    for (;;)
    {
        svc::Net::instance().poll(0U);
        dev::Eth::instance().poll_link();
        /* 链路变化由 L6 主循环同步 netif（§4.1 约束⑧：dev::Eth 不感知 svc::Net） */
        const bool link_up = dev::Eth::instance().link_up();
        if (link_up != link_up_)
        {
            link_up_ = link_up;
            svc::Net::instance().set_link(link_up);
        }
        rec_iap_poll();
        hal::Iwdg::feed();

        /* RUN：常亮；每收到一个有效 0x05 数据帧翻转一次（与数据同步）；
           数据停止 500ms 后回常亮 */
        {
            const std::uint32_t now = hal::Tick::ms();
            const std::uint32_t rx = rec_iap_rx_frames();

            if (rx != run_rx_seen_)
            {
                run_rx_seen_ = rx;
                run_blink_ = true;
                run_on_ = !run_on_;
                run_last_ms_ = now;
                hal::gpio_detail::write(BOARD_LED_RUN_PORT, BOARD_LED_RUN_PIN, run_on_);
            }
            else if (run_blink_ && (static_cast<int32_t>(now - run_last_ms_) >= static_cast<int32_t>(k_run_revert_ms)))
            {
                run_blink_ = false;
                run_on_ = true;
                hal::gpio_detail::write(BOARD_LED_RUN_PORT, BOARD_LED_RUN_PIN, true);
            }
        }

        /* 等待 0x04：会话建立后不再计时；超时落 FAILED 并按 App 有效性复位 */
        if (!rec_iap_downloading() && ((int32_t)(hal::Tick::ms() - deadline_ms) >= 0))
        {
            if (wait_for_04)
            {
                meta.update_sta = BOOT_STATE_FAILED;
                meta.last_error = IAP_ERR_TIMEOUT;
                (void)dev::BootMeta::instance().write(meta);
                hal::Log::write(hal::Log::Level::Warn, "rec", "wait 0x04 timeout, reset");
                hal::ClockTree::instance().reset();
            }
            else if (app_valid)
            {
                hal::Log::write(hal::Log::Level::Info, "rec", "idle 60s, back to app");
                hal::ClockTree::instance().reset();
            }
            deadline_ms = hal::Tick::ms() + k_wait_04_ms; /* 留在 Recovery：重新计时 */
        }

        hal::Tick::delay_ms(k_loop_ms);
    }
}

} // namespace rec
