/**
 * @file    hal_clock_tree_internal.h
 * @brief   hal::ClockTree 拆分编译单元之间的内部桥（不对 Platform 之外公开）
 *
 * hal_clock_tree.cpp（公开方法/编排）与 hal_clock_tree_impl.cpp（寄存器原语/
 * 频率缓存）共同实现 ClockTree；M13 ① 类壳收归后状态收归 ClockTree 实例成员，
 * 两 TU 经 clock_detail::Access 静态方法共享同一实例（Access 由 ClockTree 声明
 * 为 friend），本头只暴露实例访问器与寄存器原语，芯片类型不进声明。
 * ISR 锁存豁免清单：本头不持有状态；豁免成员见 hal_clock_tree.hpp。
 */

#pragma once

#include <cstdint>

#include "hal_clock_tree.hpp" /* ClockTree 完整定义（Access 访问私有成员需要） */

namespace hal
{
namespace clock_detail
{

/** @brief ClockTree 私有状态访问器：唯一实例 + 频率缓存/签名读写。 */
class Access final
{
  public:
    static ClockTree &ctree(); /**< 实例访问器（两 TU 共享同一实例） */

    /** @brief 读频率缓存（HCLK）。 */
    static std::uint32_t cached_hclk();

    /** @brief 读外设总线频率缓存。 */
    static std::uint32_t cached_pclk(Bus bus);

    /** @brief 频率缓存整体落回 HSI 基线（20MHz）。 */
    static void cache_set_hsi();

    /** @brief 频率缓存设为 HSE-PLL 成功态（200MHz）。 */
    static void cache_set_200();

    /** @brief 频率缓存设为实测解码值。 */
    static void cache_set(std::uint32_t hclk, std::uint32_t pclk1, std::uint32_t pclk2);

    /** @brief 时钟树签名快照（CFGR0 时钟字段 + CFGR2 SYSPLL + CTLR 就绪位）。 */
    static void sig_capture();

    /** @brief 签名与快照是否一致（ISR 可调用）。 */
    static bool sig_matches();
};

/** @brief 只把 SYSCLK 切到 HSI 并恢复 AHB/APB 1:1 分频；不碰 PLL。 */
void switch_hsi();

/** @brief 关断 PLL 并把输入 mux 修回 HSI 派生。前提：SYSCLK 已不在 PLL 上。 */
void pll_off_repair();

/** @brief 一次性安全落回 HSI 直连（switch+关 PLL+修 mux+频率状态）。 */
void force_hsi();

/** @brief 建立 HSE→400MHz→÷2→200MHz（前提：SYSCLK 已落 HSI、PLL 可重配）。 */
bool enter_hse_pll();

/** @brief 短超时置 HSEON 等 HSERDY（单次重试探测）。 */
bool hse_start_and_wait();

/** @brief 使能 CSS（仅在 HSE 稳定后调用，幂等）。 */
void css_on();

/** @brief 按寄存器解码当前实际频率；解码失败返回 false。 */
bool decode_hz(std::uint32_t &hclk, std::uint32_t &pclk1, std::uint32_t &pclk2);

/** @brief 当前时钟状态是否可解释（ISR 可调用）。 */
bool state_ok();

/** @brief HSE 路径健康判据（纯读）。 */
bool hse_path_alive();

/** @brief SWS 是否指向 PLL。 */
bool sws_pll();

/** @brief HSE 路径健康且跑在 HSE-PLL 上。 */
bool hse_pll_healthy();

/** @brief 调试构建 SDI printf 使能（等价 EVT debug.c 的 SDI_Printf_Enable）。 */
void sdi_printf_enable();

} // namespace clock_detail
} // namespace hal
