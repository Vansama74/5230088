/**
 * @file    dev_led.cpp
 * @brief   板载指示灯驱动：两灯独立模式状态机，poll 非阻塞翻转
 *
 * 契约见 dev_led.h 文件头；本文件实现契约 ①②③④。
 * 详见 docs/02_HAL_BSP接口设计.md §3.2
 */

#include "dev_led.h"

#include "board_pins.h"
#include "initcall.h"
#include "pl_gpio.h"
#include "pl_tick.h"

/* 闪烁模式翻转间隔 = 周期/2（亮灭各半） */
#define BLINK_500MS_TOGGLE_MS  (250U)
#define BLINK_2S_TOGGLE_MS     (1000U)
#define HEARTBEAT_1S_TOGGLE_MS (500U)

typedef struct {
    dev_led_mode_t mode;     /* 当前模式 */
    uint32_t next_toggle_ms; /* 下次翻转时刻（pl_tick_ms 口径，仅闪烁模式有效） */
} led_ctx_t;

static led_ctx_t s_stat;
static led_ctx_t s_run;

/* 闪烁模式的翻转间隔；常亮/常灭返回 0（无翻转） */
static uint32_t mode_toggle_ms(dev_led_mode_t mode)
{
    switch (mode) {
    case DEV_LED_MODE_BLINK_500MS:
        return BLINK_500MS_TOGGLE_MS;
    case DEV_LED_MODE_BLINK_2S:
        return BLINK_2S_TOGGLE_MS;
    case DEV_LED_MODE_HEARTBEAT_1S:
        return HEARTBEAT_1S_TOGGLE_MS;
    default:
        return 0U;
    }
}

/* 可用子集校验（契约④）：STAT 无 HEARTBEAT_1S，RUN 无 BLINK_*；越界/越子集归一为 OFF */
static bool stat_mode_valid(dev_led_mode_t mode)
{
    return (mode == DEV_LED_MODE_OFF) || (mode == DEV_LED_MODE_SOLID) ||
           (mode == DEV_LED_MODE_BLINK_500MS) || (mode == DEV_LED_MODE_BLINK_2S);
}

static bool run_mode_valid(dev_led_mode_t mode)
{
    return (mode == DEV_LED_MODE_OFF) || (mode == DEV_LED_MODE_HEARTBEAT_1S);
}

static void led_set(led_ctx_t *ctx, pl_port_t port, uint8_t pin, dev_led_mode_t mode)
{
    uint32_t interval = mode_toggle_ms(mode);

    ctx->mode = mode;

    /* 即时生效（契约③）：常亮立即置高；常灭与闪烁模式先置灭，闪烁模式从
       灭相起计时（interval 后首次翻亮，与原裸机主循环相位一致） */
    pl_gpio_write(port, pin, (mode == DEV_LED_MODE_SOLID));
    if (interval != 0U)
    {
        ctx->next_toggle_ms = pl_tick_ms() + interval;
    }
}

static void led_poll(led_ctx_t *ctx, pl_port_t port, uint8_t pin)
{
    uint32_t interval = mode_toggle_ms(ctx->mode);

    if (interval == 0U)
    {
        return; /* 常亮/常灭：恒等操作 */
    }

    if ((int32_t)(pl_tick_ms() - ctx->next_toggle_ms) < 0)
    {
        return; /* 未到点 */
    }

    /* tick 累计维持相位（pl_tick 契约①）：晚到只翻转一次、下次再补 */
    ctx->next_toggle_ms += interval;
    pl_gpio_toggle(port, pin);
}

void dev_led_init(void)
{
    /* 契约①：先写目标电平再切输出模式，避免毛刺；两灯初始熄灭，分区模式
       由 set_* 在 init_task 一次性段建立（docs/01 §9.4 迁移表） */
    pl_gpio_write((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);
    pl_gpio_write((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN, false);
    (void)pl_gpio_config((pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN,
                         PL_GPIO_OUT_PP, PL_PULL_NONE);

    s_stat.mode = DEV_LED_MODE_OFF;
    s_run.mode = DEV_LED_MODE_OFF;
}

void dev_led_set_stat(dev_led_mode_t mode)
{
    led_set(&s_stat, (pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN,
            stat_mode_valid(mode) ? mode : DEV_LED_MODE_OFF);
}

void dev_led_set_run(dev_led_mode_t mode)
{
    led_set(&s_run, (pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN,
            run_mode_valid(mode) ? mode : DEV_LED_MODE_OFF);
}

void dev_led_poll(void)
{
    led_poll(&s_stat, (pl_port_t)BOARD_LED_STAT_PORT, (uint8_t)BOARD_LED_STAT_PIN);
    led_poll(&s_run, (pl_port_t)BOARD_LED_RUN_PORT, (uint8_t)BOARD_LED_RUN_PIN);
}

hw_dev_initcall(dev_led_init);
