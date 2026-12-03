/**
 * @file    pl_iwdg.cpp
 * @brief   独立看门狗寄存器实现：LSI 时钟、预分频/重载换算、启动与喂狗
 *
 * 寄存器语义以 WCH EVT EXAM/IWDG 例程（V1.0.1）与 ch32v4x7_iwdg 库为准
 * （寄存器直接编程，不依赖标准外设库）；契约见 pl_iwdg.h。
 * 详见 docs/02_HAL_BSP接口设计.md §1.4
 */

#include "pl_iwdg.h"

#include "board_config.h"
#include "ch32v4x7.h"
#include "initcall.h"
#include "pl_log.h"

/* IWDG CTLR 键值（只写，读回 0） */
#define IWDG_KEY_UNLOCK             (0x5555U)   /* 预分频/重载写访问使能 */
#define IWDG_KEY_FEED               (0xAAAAU)   /* 重载计数器（喂狗） */
#define IWDG_KEY_START              (0xCCCCU)   /* 启动；之后预分频/重载锁定 */

/* IWDG STATR 状态位 */
#define IWDG_STATR_PVU              (0x01U)     /* 预分频值更新中 */
#define IWDG_STATR_RVU              (0x02U)     /* 重载值更新中 */

#define IWDG_LSI_HZ                 (40000U)    /* LSI 标称频率（数据手册 P.1） */
#define IWDG_RLR_MAX                (0x0FFFU)   /* 重载为 12 位 */
#define IWDG_UPDATE_LOOPS           (0xFFFFU)   /* PVU/RVU 清零等待上限（兜底） */

/* LSI 频率取标称 40kHz 时每 ms 计 40 tick；timeout_ms 可表示上限 =
   256 分频 × 4095 重载 / 40 = 26208 ms（≈26.2s）。 */

static bool s_running = false;      /* IWDG 无「已启动」状态位可读，用软件记录 */

err_t pl_iwdg_config(uint32_t timeout_ms)
{
    uint32_t ticks = 0U;
    uint32_t div = 4U;
    uint32_t pr = 0U;
    uint32_t reload = 0U;
    uint32_t loops = 0U;

    if (s_running) {
        return ERR_STATE;   /* 启动后预分频/重载锁定，不可再配 */
    }
    if ((timeout_ms == 0U) || (timeout_ms > ((IWDG_RLR_MAX * 256U) / 40U))) {
        return ERR_PARAM;   /* 超出可表示范围（最大约 26.2s） */
    }

    /* 预分频从 4 起翻倍，直到重载值能装入 12 位；PR 寄存器编码 = log2(div)-2 */
    ticks = timeout_ms * 40U;
    while ((ticks / div) > IWDG_RLR_MAX) {
        div <<= 1U;
        pr++;
    }
    reload = ticks / div;

    IWDG->CTLR = IWDG_KEY_UNLOCK;
    IWDG->PSCR = pr;
    while (((IWDG->STATR & IWDG_STATR_PVU) != 0U) && (loops < IWDG_UPDATE_LOOPS)) {
        loops++;
    }
    IWDG->RLDR = (uint16_t)reload;
    loops = 0U;
    while (((IWDG->STATR & IWDG_STATR_RVU) != 0U) && (loops < IWDG_UPDATE_LOOPS)) {
        loops++;
    }

    return ERR_OK;
}

void pl_iwdg_init(void)
{
    if (pl_iwdg_config((uint32_t)BOARD_IWDG_TIMEOUT_MS) != ERR_OK) {
        pl_log(PL_LOG_ERR, "iwdg", "config %u ms failed",
               (unsigned)BOARD_IWDG_TIMEOUT_MS);
    }
}

err_t pl_iwdg_start(void)
{
    if (s_running) {
        return ERR_OK;
    }

    IWDG->CTLR = IWDG_KEY_START;
    pl_iwdg_feed();     /* 启动即首喂，保证完整超时窗口 */
    s_running = true;

    return ERR_OK;
}

void pl_iwdg_feed(void)
{
    IWDG->CTLR = IWDG_KEY_FEED;
}

bool pl_iwdg_is_running(void)
{
    return s_running;
}

hw_pl_initcall(pl_iwdg_init);
