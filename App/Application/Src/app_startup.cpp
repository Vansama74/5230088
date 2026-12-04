/**
 * @file    app_startup.cpp
 * @brief   app::Startup 实现：启动编排 + HardFault 兜底（docs/②架构契约/①架构与总规划.md §3.3）
 *
 * 与原 main 内联编排的差异：无行为变化，只把顺序知识收进类（2026-12-04）。
 * HardFault 兜底：App 启动早期 trap 时（mtvec 已指向 App 表）会进这里。
 * 原 weak Default_Handler 是死循环 → IWDG 5s 复位风暴，现场无处可查
 * （2026-12-04 板上实证：tick 停在 836ms、反复重启）。改为记录现场后软复位，
 * 现场由 hal::Fault 落 .noinit（软件复位不清、不在 .bss 清零范围）。
 */

#include "app_startup.h"

#include <stddef.h>

#include "app_qp.h"
#include "board_config.h"
#include "crc_utils.h"
#include "dev_eth.h"
#include "fw_version.h"
#include "hal_crc.hpp"
#include "hal_fault.hpp"
#include "hal_gpio.hpp"
#include "hal_iwdg.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"
#include "initcall.h"
#include "pl_net.h"
#include "pl_sys.h"
#include "qp_port.hpp"

namespace app {

volatile bool Startup::s_ao_ready = false;

Startup &Startup::instance()
{
    static Startup inst;
    return inst;
}

bool Startup::ao_ready()
{
    return s_ao_ready;
}

void Startup::mark_ao_ready()
{
    s_ao_ready = true;
}

namespace {

/* 横幅：产品码/目标/版本与时钟状态（原 main 前两条日志） */
void banner()
{
    hal::Log::write(hal::Log::Level::Info, "app", "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);
    hal::Log::write(hal::Log::Level::Info, "clk", "sysclk %lu Hz pclk %lu css %s", (unsigned long)pl_sys_clk_hz(),
           (unsigned long)pl_sys_pclk_hz(0U), pl_sys_css_enabled() ? "on" : "off");
}

/* CRC 自检聚合：Kernel 向量链 + Platform 字节流向量均在 hal::Crc::selftest 内 */
void crc_selftest()
{
    if (!hal::Crc::selftest()) {
        hal::Log::write(hal::Log::Level::Err, "crc", "selftest failed");
    }
}

/* 网口 bring-up：MAC 由 dev_eth_init 派生，此处启动收发与 netif。
   QK 调度器尚未运行，hal::Tick::delay_ms 走 TIM6 忙等（≤3s）；
   IWDG 可能已由 Boot/Recovery 启动（无法停止），进入 3s 等待前先喂满窗口。 */
void eth_bringup()
{
    std::uint8_t mac[6] = {0U, 0U, 0U, 0U, 0U, 0U};

    if (dev_eth_get_mac(mac) == ERR_OK) {
        hal::Log::write(hal::Log::Level::Info, "eth", "mac %02x:%02x:%02x:%02x:%02x:%02x",
               mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }

    hal::Iwdg::feed();
    const err_t err = dev_eth_start();
    if (err != ERR_OK) {
        /* 启动 bring-up 失败（ERR_TIMEOUT：3s 未插线）：网口重建由 NetAO
           的 1s 链路轮询按 5s 间隔自动重试 */
        hal::Log::write(hal::Log::Level::Err, "eth", "bring-up failed %d", (int)err);
        return;
    }

    std::uint8_t ip[4] = {0U, 0U, 0U, 0U};
    std::uint8_t mask[4] = {0U, 0U, 0U, 0U};
    std::uint8_t gw[4] = {0U, 0U, 0U, 0U};
    if (pl_net_get_ip(ip, mask, gw) == ERR_OK) {
        hal::Log::write(hal::Log::Level::Info, "net", "ip %u.%u.%u.%u mask %u.%u.%u.%u gw %u.%u.%u.%u",
               ip[0], ip[1], ip[2], ip[3], mask[0], mask[1], mask[2], mask[3],
               gw[0], gw[1], gw[2], gw[3]);
    }
}

} // namespace

void Startup::run()
{
    pl_sys_init();
    /* 时基先于一切延时依赖初始化：hw initcall 里有 ETH 等模块在 hal_tick
       之前调用 pl_delay_ms（2026-12-04 板上实证死等点）。 */
    hal::Tick::init();
    /* 首启喂狗：Boot 跳转前 IWDG 已在运行（Boot/Recovery 启动的，无法停止），
       App 启动链 dev_eth_start 可阻塞 3s，若不在早期喂狗，慢安装（>20s）后
       首启会被 5s 超时咬死 → 未确认计数累积（2026-12-04 板上实证）。 */
    hal::Iwdg::feed();
    hal::gpio_detail::init_ports();
    initcall_run(__hw_initcall_start, __hw_initcall_end); /* 含 dev_led_init（两灯 GPIO） */
    app_qp_init();                                       /* QP/QK 内核与事件框架就绪 */
    hal::Iwdg::feed();

    banner();
    hal::Fault::report_on_boot(); /* 上次 trap/QP 断言现场（.noinit 跨复位保留） */
    crc_selftest();
    eth_bringup();

    /* sw 段 initcall：AO 启动编排（app_ao_start.cpp：Led→Supervisor→Net→
       Test→Diag，DiagAO 最后启动 IWDG） */
    initcall_run(__sw_initcall_start, __sw_initcall_end);

    /* QK 内核启动：QK_INIT 已在 QF::init 完成（软件中断配置）；run 进入
       idle 循环，永不返回 */
    QP::QF::run();
}

} // namespace app

/* HardFault 兜底（ISR 向量覆盖 startup 的 weak 定义）：
   现场落 hal::Fault（.noinit），随后软复位重走启动链 */
extern "C" void HardFault_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void HardFault_Handler(void)
{
    hal::Fault::record_hardfault();
    pl_sys_reset();
}
