/**
 * @file    hal_iwdg.cpp
 * @brief   hal::Iwdg 实现：独立看门狗寄存器编程（LSI 时钟、预分频/重载换算）
 *
 * 寄存器语义以 WCH EVT EXAM/IWDG 例程（V1.0.1）与 ch32v4x7_iwdg 库为准
 * （寄存器直接编程，不依赖标准外设库）；契约见 hal_iwdg.hpp。
 * 详见 docs/02_HAL_BSP接口设计.md §1.4
 */

#include "hal_iwdg.hpp"

#include "board_config.h"
#include "ch32v4x7.h"
#include "initcall.h"
#include "hal_log.hpp"

namespace {

/* IWDG CTLR 键值（只写，读回 0） */
constexpr std::uint16_t k_key_unlock = 0x5555U; /* 预分频/重载写访问使能 */
constexpr std::uint16_t k_key_feed = 0xAAAAU;   /* 重载计数器（喂狗） */
constexpr std::uint16_t k_key_start = 0xCCCCU;  /* 启动；之后预分频/重载锁定 */

/* IWDG STATR 状态位 */
constexpr std::uint32_t k_statr_pvu = 0x01U; /* 预分频值更新中 */
constexpr std::uint32_t k_statr_rvu = 0x02U; /* 重载值更新中 */

constexpr std::uint32_t k_lsi_hz = 40000U;  /* LSI 标称频率（数据手册 P.1） */
constexpr std::uint32_t k_rlr_max = 0x0FFFU; /* 重载为 12 位 */
constexpr std::uint32_t k_update_loops = 0xFFFFU; /* PVU/RVU 清零等待上限（兜底） */

/* LSI 频率取标称 40kHz 时每 ms 计 40 tick；timeout_ms 可表示上限 =
   256 分频 × 4095 重载 / 40 = 26208 ms（≈26.2s）。 */

bool s_running = false; /* IWDG 无「已启动」状态位可读，用软件记录 */

} // namespace

namespace hal {

err_t Iwdg::config(std::uint32_t timeout_ms)
{
    std::uint32_t ticks = 0U;
    std::uint32_t div = 4U;
    std::uint32_t pr = 0U;
    std::uint32_t reload = 0U;
    std::uint32_t loops = 0U;

    if (s_running) {
        return ERR_STATE; /* 启动后预分频/重载锁定，不可再配 */
    }
    if ((timeout_ms == 0U) || (timeout_ms > ((k_rlr_max * 256U) / 40U))) {
        return ERR_PARAM; /* 超出可表示范围（最大约 26.2s） */
    }

    /* 预分频从 4 起翻倍，直到重载值能装入 12 位；PR 寄存器编码 = log2(div)-2 */
    ticks = timeout_ms * 40U;
    while ((ticks / div) > k_rlr_max) {
        div <<= 1U;
        pr++;
    }
    reload = ticks / div;

    IWDG->CTLR = k_key_unlock;
    IWDG->PSCR = static_cast<std::uint16_t>(pr);
    while (((IWDG->STATR & k_statr_pvu) != 0U) && (loops < k_update_loops)) {
        loops++;
    }
    IWDG->RLDR = static_cast<std::uint16_t>(reload);
    loops = 0U;
    while (((IWDG->STATR & k_statr_rvu) != 0U) && (loops < k_update_loops)) {
        loops++;
    }

    return ERR_OK;
}

void Iwdg::init()
{
    if (config(static_cast<std::uint32_t>(BOARD_IWDG_TIMEOUT_MS)) != ERR_OK) {
        hal::Log::write(hal::Log::Level::Err, "iwdg", "config %u ms failed",
               (unsigned)BOARD_IWDG_TIMEOUT_MS);
    }
}

err_t Iwdg::start()
{
    if (s_running) {
        return ERR_OK;
    }

    IWDG->CTLR = k_key_start;
    feed(); /* 启动即首喂，保证完整超时窗口 */
    s_running = true;

    return ERR_OK;
}

void Iwdg::feed()
{
    IWDG->CTLR = k_key_feed;
}

bool Iwdg::is_running()
{
    return s_running;
}

} // namespace hal

/* 类静态成员不能直接进 initcall 宏（:: 无法拼接符号名）：用文件级垫片转发 */
static void hal_iwdg_initcall(void)
{
    hal::Iwdg::init();
}

hw_pl_initcall(hal_iwdg_initcall);
