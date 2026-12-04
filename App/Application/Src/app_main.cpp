/**
 * @file    app_main.cpp
 * @brief   App 目标入口（QK 单栈内核骨架）
 *
 * 启动编排（QK 化，docs/09 §3.7）：
 *   main()           hw 段 initcall → QP/QK 初始化（QF::init + 事件池 + TIM6
 *                    tick）→ 横幅/自检 → dev_eth_start（QK 尚未运行，
 *                    hal::Tick::delay_ms 走 TIM6 忙等，PHY 自协商 ≤3s）→ sw 段
 *                    initcall（AO 启动，含 IWDG）→ QF::run()（QK 调度器，
 *                    永不返回）。
 *
 * 与原 FreeRTOS 骨架的差异：
 *  - 无 init_task / compat_task：网口 bring-up 在 main 上下文完成；
 *  - 无 CMSIS-RTOS2 / osKernel*：调度由 QP::QF::run() 启动（QK 内核）；
 *  - 单栈：main 栈即全部 AO/ISR 的运行栈（约 53KB，水位见 Diag stk 行）。
 */

#include <stddef.h>

#include "board_config.h"
#include "crc_utils.h"
#include "qp_port.hpp"
#include "dev_eth.h"
#include "fw_version.h"
#include "initcall.h"
#include "hal_crc.hpp"
#include "hal_gpio.hpp"
#include "hal_iwdg.hpp"
#include "hal_log.hpp"
#include "pl_net.h"
#include "pl_sys.h"
#include "hal_tick.hpp"

/* CRC 自检：Kernel 固定向量由 crc_utils_selftest() 完成；这里只补 Platform
   硬件 CRC（hal::Crc::compute）的字节流口径验证（docs/02 §2.2、§10.2） */
#define CRC_VECTOR_DIGITS (0x0376E6E7U) /**< "123456789"，字节流口径 */
#define CRC_VECTOR_EMPTY  (0xFFFFFFFFU) /**< 空输入返回初值 */

static bool app_crc_selftest(void)
{
    static const uint8_t s_digits[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};

    if (crc_utils_selftest() != ERR_OK)
    {
        return false;
    }
    if (hal::Crc::compute(s_digits, 9U) != CRC_VECTOR_DIGITS)
    {
        return false;
    }
    if (hal::Crc::compute(NULL, 0U) != CRC_VECTOR_EMPTY)
    {
        return false;
    }

    return true;
}

/* QP/QK 框架初始化（app_qp.cpp，C 链接）：QF::init + 事件池 + TIM6 tick */
extern "C" void app_qp_init(void);

/* HardFault 兜底：App 启动早期 trap 时（mtvec 已指向 App 表）会进这里。
   原 weak Default_Handler 是死循环 → IWDG 5s 复位风暴，现场无处可查
   （2026-12-04 板上实证：tick 停在 836ms、反复重启）。改为记录现场后软复位。
   记录放 .noinit（软件复位不清、不在 .bss 清零范围）：
   [0]=0xDEADF00D, [1]=mepc, [2]=mcause, [3]=mtval, [4]=发生次数。 */
static volatile uint32_t g_fault_rec[6] __attribute__((section(".noinit")));

extern "C" void HardFault_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void HardFault_Handler(void)
{
    g_fault_rec[0] = 0xDEADF00DU;
    __asm__ volatile("csrr %0, mepc" : "=r"(g_fault_rec[1]));
    __asm__ volatile("csrr %0, mcause" : "=r"(g_fault_rec[2]));
    __asm__ volatile("csrr %0, mtval" : "=r"(g_fault_rec[3]));
    g_fault_rec[4] = g_fault_rec[4] + 1U;
    pl_sys_reset();
}

int main(void)
{
    uint8_t ip[4] = {0};
    uint8_t mask[4] = {0};
    uint8_t gw[4] = {0};
    uint8_t mac[6] = {0};
    err_t err = ERR_OK;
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

    hal::Log::write(hal::Log::Level::Info, "app", "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);
    hal::Log::write(hal::Log::Level::Info, "clk", "sysclk %lu Hz pclk %lu css %s", (unsigned long)pl_sys_clk_hz(),
           (unsigned long)pl_sys_pclk_hz(0U), pl_sys_css_enabled() ? "on" : "off");
    if (g_fault_rec[0] == 0xDEADF00DU)
    {
        /* 上次运行 trap 现场（.noinit 跨复位保留）：定位早期崩溃用 */
        hal::Log::write(hal::Log::Level::Err, "fault", "prev trap mepc=%08lx mcause=%lu mtval=%08lx n=%lu",
               (unsigned long)g_fault_rec[1], (unsigned long)g_fault_rec[2],
               (unsigned long)g_fault_rec[3], (unsigned long)g_fault_rec[4]);
        g_fault_rec[0] = 0U;
    }
    if (!app_crc_selftest())
    {
        hal::Log::write(hal::Log::Level::Err, "crc", "selftest failed");
    }

    /* 网口 bring-up：MAC 由 dev_eth_init 派生，此处启动收发与 netif。
       QK 调度器尚未运行，hal::Tick::delay_ms 走 TIM6 忙等（≤3s）；
       IWDG 可能已由 Boot/Recovery 启动（无法停止），进入 3s 等待前先喂满窗口。 */
    if (dev_eth_get_mac(mac) == ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Info, "eth", "mac %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }

    hal::Iwdg::feed();
    err = dev_eth_start();
    if (err != ERR_OK)
    {
        /* 启动 bring-up 失败（ERR_TIMEOUT：3s 未插线）：网口重建由 NetAO
           的 1s 链路轮询按 5s 间隔自动重试 */
        hal::Log::write(hal::Log::Level::Err, "eth", "bring-up failed %d", (int)err);
    }
    else if (pl_net_get_ip(ip, mask, gw) == ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Info, "net", "ip %u.%u.%u.%u mask %u.%u.%u.%u gw %u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3],
               mask[0], mask[1], mask[2], mask[3], gw[0], gw[1], gw[2], gw[3]);
    }

    /* sw 段 initcall：AO 启动编排（app_ao_start.cpp：Led→Supervisor→Net→
       Test→Diag，DiagAO 最后启动 IWDG） */
    initcall_run(__sw_initcall_start, __sw_initcall_end);

    /* QK 内核启动：QK_INIT 已在 QF::init 完成（软件中断配置）；run 进入
       idle 循环，永不返回 */
    QP::QF::run();

    /* 调度器不返回；防御性占位 */
    for (;;)
    {
    }
}
