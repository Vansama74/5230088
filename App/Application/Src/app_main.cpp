/**
 * @file    app_main.cpp
 * @brief   App 目标入口（RTOS 骨架）：hw initcall → init_task → 临时兼容任务
 *
 * 启动编排（docs/01 §8，RTOS 骨架阶段已实施）：
 *   main()           hw 段 initcall（RTOS 前，含 dev_led_init）→ 横幅/自检
 *                    → osKernelInitialize → 创建 init_task（静态 TCB/栈）
 *                    → 关中断 → osKernelStart()；
 *   init_task        注册延时委托 → dev_eth_start（网口 bring-up，PHY 自协商经
 *                    pl_delay_ms 让出）→ sw 段 initcall（含 SysTick 节拍联动回调
 *                    注册）→ 创建兼容任务 → 退出；
 *   compat_task      临时形态：单一任务承接原裸机主循环全部职责（时钟服务、
 *                    网口轮询/链路/重建、拨码选择的 TCP/UDP 测试、IWDG 喂、
 *                    LED 心跳、日志出环），下一阶段按 docs/01 §9 拆网络任务/
 *                    周期维护任务。
 *
 * 分区指示灯（docs/02 §3.2）：app 阶段 LED_STAT 常亮、LED_RUN 1s 周期心跳，
 * 模式经 Device 层 dev_led 在 init_task 一次性段设置，翻转由兼容任务循环体内
 * 的 dev_led_poll() 驱动（存活语义：任务卡死即停闪）。
 * 详见 docs/01_架构总览.md §8、docs/02_HAL_BSP接口设计.md §1.0
 */

#include <stddef.h>

#include "FreeRTOS.h"
#include "app_net_test.h"
#include "app_rtos.h"
#include "app_uart_test.h"
#include "board_config.h"
#include "cmsis_os2.h"
#include "crc_utils.h"
#include "dev_eth.h"
#include "dev_led.h"
#include "fw_version.h"
#include "initcall.h"
#include "pl_crc.h"
#include "pl_gpio.h"
#include "pl_iwdg.h"
#include "pl_log.h"
#include "pl_net.h"
#include "pl_sys.h"
#include "pl_tick.h"
#include "pl_uart.h"
#include "task.h"

#define MAIN_LOOP_PERIOD_MS   (1U)
#define UART_RESYNC_WAIT_MS   (20U)
#define ETH_REBUILD_PERIOD_MS (5000U)

#define TICK_CHECK_PERIOD_MS (10000U) /**< 调度器 tick 核验日志周期（验收 b/c） */

/* 静态任务内存（静态分配纪律，docs/01 §8）：init_task 与兼容任务各 512 字栈。
   兼容任务承接原主循环（含 lwip 轮询调用链），栈按裸机主栈同量级预留。 */
#define APP_TASK_STACK_WORDS (512U)

static StaticTask_t s_init_tcb;
static uint32_t s_init_stack[APP_TASK_STACK_WORDS];
static StaticTask_t s_compat_tcb;
static uint32_t s_compat_stack[APP_TASK_STACK_WORDS];

static void init_task(void *arg);
static void compat_task(void *arg);

/* CRC 自检：Kernel 固定向量由 crc_utils_selftest() 完成；这里只补 Platform
   硬件 CRC（pl_crc32）的字节流口径验证（docs/02 §2.2、§10.2） */
#define CRC_VECTOR_DIGITS (0x0376E6E7U) /**< "123456789"，字节流口径 */
#define CRC_VECTOR_EMPTY  (0xFFFFFFFFU) /**< 空输入返回初值 */

static bool app_crc_selftest(void)
{
    static const uint8_t s_digits[9] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};

    if (crc_utils_selftest() != ERR_OK)
    {
        return false;
    }
    if (pl_crc32(s_digits, 9U) != CRC_VECTOR_DIGITS)
    {
        return false;
    }
    if (pl_crc32(NULL, 0U) != CRC_VECTOR_EMPTY)
    {
        return false;
    }

    return true;
}

static bool s_eth_rebuild_pending = false;
static uint32_t s_eth_rebuild_due_ms = 0U;

/* 网口重建：成功即清待办；失败置待办并由兼容任务每 5s 重试（非阻塞，不占死循环）。 */
static void app_eth_rebuild(void)
{
    if (dev_eth_restart() == ERR_OK)
    {
        s_eth_rebuild_pending = false;
        return;
    }

    s_eth_rebuild_pending = true;
    s_eth_rebuild_due_ms = pl_tick_ms() + ETH_REBUILD_PERIOD_MS;
    pl_log(PL_LOG_ERR, "net", "eth rebuild failed, retry in %u ms", (unsigned)ETH_REBUILD_PERIOD_MS);
}

/* 时钟变化后按新 PCLK 重算 USART1 BRR。发送忙时最多等 20ms（一帧日志量级），
   仍在忙说明上一帧被时钟切换打断，直接重建 USART 丢弃残余字节——否则波特率
   会一直停在旧 PCLK 上，后续日志全部乱码。调度器运行后 pl_delay_ms 让出。 */
static void app_uart_resync(void)
{
    pl_uart_handle_t uart = pl_uart_get(PL_UART1);
    uint32_t start = pl_tick_ms();

    while (pl_uart_set_baud(uart, BOARD_UART_BAUD) == ERR_BUSY)
    {
        if ((int32_t)(pl_tick_ms() - start) >= (int32_t)UART_RESYNC_WAIT_MS)
        {
            (void)pl_uart_stop(uart);
            pl_uart_init();
            return;
        }
        pl_delay_ms(1U);
    }
}

/* 时钟事件处理：先修波特率再打日志（顺序不能反），恢复事件还要重建网口。
   失效期间 pl_sys 已把频率按硬件实际状态解码并重配 TIM6/SysTick（后者经
   app_rtos 回调），这里只面向用户态。 */
static void app_clk_event(uint32_t events)
{
    bool recovered = (events & PL_SYS_EV_HSE_RECOVERED) != 0U;

    app_uart_resync();

    if ((events & PL_SYS_EV_CSS_TRIGGERED) != 0U)
    {
        pl_log(PL_LOG_ERR, "clk", "css triggered #%lu, hse lost via hardware fallback",
               (unsigned long)pl_sys_css_events());
    }
    if ((events & PL_SYS_EV_HSE_LOST) != 0U)
    {
        pl_log(PL_LOG_ERR, "clk", "hse lost, adopt %lu Hz pclk %lu", (unsigned long)pl_sys_clk_hz(),
               (unsigned long)pl_sys_pclk_hz(0U));
    }
    if (recovered)
    {
        pl_log(PL_LOG_INFO, "clk", "hse recovered, sysclk %lu Hz", (unsigned long)pl_sys_clk_hz());
    }
    else if (((events & PL_SYS_EV_CLK_CHANGED) != 0U) && ((events & PL_SYS_EV_HSE_LOST) == 0U))
    {
        pl_log(PL_LOG_WARN, "clk", "clock changed, sysclk %lu Hz", (unsigned long)pl_sys_clk_hz());
    }

    if (recovered)
    {
        /* ETHPLL 在 HSE 失效期间失锁、PHY 无时钟：必须重建 MAC/PHY 才能恢复上网口 */
        app_eth_rebuild();
    }
}

/* CPU 周期计数（RISC-V mcycle，机器模式可直接读）：用于循环体忙时统计。
   32 位在 200MHz 下约 21.5s 回绕，单轮/单窗口差值远小于该范围，无符号相减即可。
   pl_tick_us() 在 ISR 被推迟时会跳 1ms（s_ms 与 CNT 不同步），不适合 µs 级测量。 */
static uint32_t app_cpu_cycles(void)
{
    uint32_t cycles = 0U;

    __asm__ volatile("csrr %0, mcycle" : "=r"(cycles));

    return cycles;
}

static uint32_t app_cycles_to_us(uint32_t cycles)
{
    uint32_t mhz = pl_sys_clk_hz() / 1000000U;

    return (mhz == 0U) ? 0U : (cycles / mhz);
}

/*
 * 临时兼容任务（docs/01 §9.4 迁移前的过渡形态）：承接原裸机主循环全部职责，
 * 1 tick 节拍循环。IWDG 喂狗在这里而非 idle hook：本任务即系统最低优先级
 * 用户任务（init_task 已退出），与 3833024 的「最低优先级周期任务喂狗」一致，
 * 保留「主路径卡死 → 停喂 → 复位」的裸机等价语义；HSE 停振期间本任务在 HSI
 * 下照常运行（TIM6/SysTick 均由回调重配），喂狗不中断，不会形成复位循环。
 */
static void compat_task(void *arg)
{
    TickType_t last_tick = 0U;
    uint32_t last_ms = 0U;
    uint32_t busy_sum_cy = 0U;      /* 循环体忙时累计（CPU 周期），每 10s 归零 */
    uint32_t busy_max_cy = 0U;      /* 单轮循环体忙时最大值（CPU 周期） */
    uint32_t busy_cnt = 0U;         /* 忙时样本数（= 轮数） */

    (void)arg;

    /* IWDG 启动（docs/02 §1.0/§1.4）：放在网口 bring-up（init_task 已跑完，
       最长阻塞 ≈5.2s）之后、本任务首轮——启动路径不被误杀；此后每轮喂狗，
       单次迭代最坏阻塞 ≈2.2s < 5s 超时（board_config.h）。 */
    (void)pl_iwdg_start();

    last_tick = xTaskGetTickCount();
    last_ms = pl_tick_ms();

    for (;;)
    {
        uint32_t loop_t0_cy = app_cpu_cycles();
        uint32_t clk_events = 0U;

        /* 看门狗签到（docs/02 §1.4 约束 2：只在最低优先级任务喂狗） */
        pl_iwdg_feed();

        /* ISR 日志事件出环（UART 通道）；RTT 单通道时为空操作 */
        pl_log_poll();

        /* 时钟服务：ISR 只检测，真正的自适应/重试/恢复在这里做（会改 TIM6
           时基并经 app_rtos 回调重算 SysTick CMP，tick 保持 1kHz） */
        pl_sys_clk_service();
        clk_events = pl_sys_clk_events_take();
        if (clk_events != 0U)
        {
            app_clk_event(clk_events);
        }

        if (s_eth_rebuild_pending && ((int32_t)(pl_tick_ms() - s_eth_rebuild_due_ms) >= 0))
        {
            app_eth_rebuild();
        }

        pl_net_poll();
        app_net_test_poll();    /* 拨码模式选择的 TCP/UDP 测试（mode 0/1），须在收包之后 */
        app_uart_test_poll();   /* 拨码模式选择的串口底层测试（mode 2..6，RTT 口径） */
        dev_eth_poll_link();

        /* LED 存活心跳（docs/02 §3.2）：翻转由 dev_led_poll() 在任务循环体
           驱动（模式在 init_task 已 set，内部 tick 累计、非阻塞）。本调用点
           即存活语义锚点——任务卡死在本节之前则不再 poll，LED 停闪 */
        dev::Led::stat().poll();
        dev::Led::run().poll();

        /* 调度器运行证据（验收 b/c）：每 10s 打一次 xTaskGetTickCount 增量与
           pl_tick_ms 增量。两者名义同为 1kHz，正常应 tickd ≈ msd（±2%）；
           HSE 注入失效期间若 SysTick 联动失效（CMP 未重算），tickd 会掉到
           msd 的 1/9 或 1/10，此日志直接暴露问题。 */
        if ((int32_t)(pl_tick_ms() - last_ms) >= (int32_t)TICK_CHECK_PERIOD_MS)
        {
            uint32_t ms_now = pl_tick_ms();
            TickType_t tick_now = xTaskGetTickCount();
            uint32_t span_ms = ms_now - last_ms;
            uint32_t busy_avg = (busy_cnt == 0U) ? 0U : app_cycles_to_us(busy_sum_cy / busy_cnt);
            uint32_t permille = (span_ms == 0U) ? 0U : (app_cycles_to_us(busy_sum_cy) / span_ms);

            pl_log(PL_LOG_INFO, "os", "tick %lu ms %lu (delta %lu / %lu, expect ~1000/1s) stack %u",
                   (unsigned long)tick_now, (unsigned long)ms_now, (unsigned long)(tick_now - last_tick),
                   (unsigned long)(ms_now - last_ms), (unsigned)uxTaskGetStackHighWaterMark(NULL));
            /* 循环体忙时/CPU 占用（mcycle 实测）：压测时判断瓶颈是节拍、描述符
               还是算力的直接证据。busy_*_cy 是周期数，/主频 换算成 µs；
               busy_sum_cy/span_ms 的单位是 µs/ms，数值即千分比（‰） */
            pl_log(PL_LOG_INFO, "os", "loop busy avg %lu max %lu us, load ~%lu.%lu%%",
                   (unsigned long)busy_avg, (unsigned long)app_cycles_to_us(busy_max_cy),
                   (unsigned long)(permille / 10U), (unsigned long)(permille % 10U));
            last_tick = tick_now;
            last_ms = ms_now;
            busy_sum_cy = 0U;
            busy_max_cy = 0U;
            busy_cnt = 0U;
        }

        {
            uint32_t dt_cy = app_cpu_cycles() - loop_t0_cy;

            busy_sum_cy += dt_cy;
            if (dt_cy > busy_max_cy)
            {
                busy_max_cy = dt_cy;
            }
            busy_cnt++;
        }

        (void)osDelay(MAIN_LOOP_PERIOD_MS);
    }
}

/*
 * init_task（静态 TCB/栈，osPriorityHigh）：调度器已运行。顺序即契约：
 * ① 分区指示灯模式（STAT 常亮、RUN 1s 心跳，经 dev_led_set_*）；② 延时
 *    委托最先注册——随后的 dev_eth_start 里 PHY 自协商等 pl_delay_ms
 *    全部让出（评审遗留项④）；③ 网口 bring-up；④ sw 段 initcall（注册
 *    SysTick 节拍联动回调等）；⑤ 创建兼容任务；⑥ 退出（职责移交）。
 */
static void init_task(void *arg)
{
    uint8_t ip[4] = {0};
    uint8_t mask[4] = {0};
    uint8_t gw[4] = {0};
    uint8_t mac[6] = {0};
    err_t err = ERR_OK;

    (void)arg;

    /* 分区指示灯（docs/02 §3.2，§9.4 迁移表「分区指示灯初始化 → init_task」）：
       STAT 常亮、RUN 1s 心跳；翻转由兼容任务循环体的 dev_led_poll() 驱动 */
    dev::Led::stat().set(dev::LedMode::Solid);
    dev::Led::run().set(dev::LedMode::Heartbeat1s);

    app_rtos_setup();

    /* 网口最小闭环：MAC 由 dev_eth_init 派生，此处启动收发与 netif */
    if (dev_eth_get_mac(mac) == ERR_OK)
    {
        pl_log(PL_LOG_INFO, "eth", "mac %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    }

    err = dev_eth_start();
    if (err != ERR_OK)
    {
        /* 启动 bring-up 失败（裁决 8+14，docs/01 §9.1 触发条件清单）：
           ERR_TIMEOUT（3s 未插线）同样计入失败；调用一次 app_eth_rebuild()
           进入 5s 非阻塞无限重试——重建成功即清待办，失败由兼容任务每 5s 重试 */
        pl_log(PL_LOG_ERR, "eth", "bring-up failed %d", (int)err);
        app_eth_rebuild();
    }
    else if (pl_net_get_ip(ip, mask, gw) == ERR_OK)
    {
        pl_log(PL_LOG_INFO, "net", "ip %u.%u.%u.%u mask %u.%u.%u.%u gw %u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3],
               mask[0], mask[1], mask[2], mask[3], gw[0], gw[1], gw[2], gw[3]);
    }

    /* sw 段 initcall：调度器运行后的软件初始化（本阶段含 SysTick 节拍联动
       回调注册；后续 §9 任务拆分时扩展） */
    initcall_run(__sw_initcall_start, __sw_initcall_end);

    {
        const osThreadAttr_t compat_attr = {
            .name = "compat",
            .attr_bits = 0U,
            .cb_mem = &s_compat_tcb,
            .cb_size = sizeof(s_compat_tcb),
            .stack_mem = s_compat_stack,
            .stack_size = sizeof(s_compat_stack),
            .priority = osPriorityNormal,
            .tz_module = 0U,
            .reserved = 0U,
        };

        if (osThreadNew(compat_task, NULL, &compat_attr) == NULL)
        {
            taskDISABLE_INTERRUPTS();
            for (;;)
            {
            }
        }
    }

    osThreadExit();
}

/* QP 框架初始化（app_qp.cpp，C 链接）：QF::init，必须在 AO 构造/启动前 */
extern "C" void app_qp_init(void);

int main(void)
{
    pl_sys_init();
    pl_gpio_init();
    initcall_run(__hw_initcall_start, __hw_initcall_end); /* 含 dev_led_init（hw_dev 段，两灯 GPIO 初始化） */
    app_qp_init();                                       /* QP 8.1.6：tick 源与事件框架就绪 */

    pl_log(PL_LOG_INFO, "app", "%s %s v%s", PRODUCT_CODE, BUILD_TARGET_NAME, FW_VERSION);
    pl_log(PL_LOG_INFO, "clk", "sysclk %lu Hz pclk %lu css %s", (unsigned long)pl_sys_clk_hz(),
           (unsigned long)pl_sys_pclk_hz(0U), pl_sys_css_enabled() ? "on" : "off");
    if (!app_crc_selftest())
    {
        pl_log(PL_LOG_ERR, "crc", "selftest failed");
    }

    /* RTOS 骨架启动编排（docs/01 §8）：初始化内核状态 → 创建 init_task
       （静态 TCB/栈）→ 关全局中断 → 启动调度器。
       关中断原因：本工程 startup 的 mstatus=0x688 复位即带 MIE（裸机基线），
       而 WCH port 在 xPortStartFirstTask 才正式开中断；vPortSetupTimerInterrupt
       使能 SysTick 后、pxCurrentTCB 就绪前的窗口内若 tick 中断进来会执行
       未初始化状态的 xTaskIncrementTick。与 WCH EVT 例程（mstatus=0x1E00
       复位不带 MIE）对齐该语义，首任务启动时由 port 统一开中断。 */
    if (osKernelInitialize() != osOK)
    {
        for (;;)
        {
        }
    }
    {
        const osThreadAttr_t init_attr = {
            .name = "init_task",
            .attr_bits = 0U,
            .cb_mem = &s_init_tcb,
            .cb_size = sizeof(s_init_tcb),
            .stack_mem = s_init_stack,
            .stack_size = sizeof(s_init_stack),
            .priority = osPriorityHigh,
            .tz_module = 0U,
            .reserved = 0U,
        };

        if (osThreadNew(init_task, NULL, &init_attr) == NULL)
        {
            for (;;)
            {
            }
        }
    }

    taskDISABLE_INTERRUPTS();
    (void)osKernelStart();

    /* 调度器不返回；防御性占位 */
    for (;;)
    {
    }
}
