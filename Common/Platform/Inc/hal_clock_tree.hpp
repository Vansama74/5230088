/**
 * @file    hal_clock_tree.hpp
 * @brief   受控时钟树寄存器操作（M12-c）：建立/回退/复位/跳转/唯一 ID/复位原因
 *
 * 契约（改错静默致现场故障）：① init 必须先于任何依赖 PCLK 的初始化；
 * ② hclk_hz 返回实测值（按寄存器解码），非宏常量；③ HSE 停振状态机唯一归
 * hal::HseMonitor（裁决 #28），本类只执行受控寄存器操作、不做状态迁移；
 * ④ jump/deinit 的寄存器顺序是板上实证的救命逻辑，不得改动。
 * M13 ① 类壳收归：状态收归实例成员；ISR 锁存豁免清单见 hal_clock_tree.cpp 文件头。详见 docs/②架构契约/②接口契约.md §2.11。
 */

#pragma once

#include <cstdint>

#include "err_code.h"
#include "hal_clock.hpp" /* Bus 定义（§1.4） */

namespace hal
{

namespace clock_detail
{
class Access; /**< 内部桥访问器（hal_clock_tree_internal.h 定义；本类 friend） */
} // namespace clock_detail

/** @brief 复位原因（RSTSCKR 解码，纯读不清标志）。 */
struct ResetCause
{
    std::uint32_t raw; /**< 复位状态寄存器原值 */
    bool por;          /**< 上电/掉电复位 */
    bool pin;          /**< NRST 引脚复位 */
    bool iwdg;         /**< 独立看门狗复位 */
    bool soft;         /**< 软件复位 */
    bool lowpower;     /**< 低功耗复位 */
};

/** @brief 时钟树：受控寄存器操作与频率缓存（HSE 状态机不在此类）。 */
class ClockTree final
{
  public:
    /** @brief 时钟树形态。 */
    enum class Config : std::uint8_t
    {
        HsiOnly = 0U,   /**< Boot：仅 HSI 20MHz，不驱动不稳定的 HSE 晶振 */
        HsePll200 = 1U, /**< App/Recovery：HSE×16→SYSPLL→HCLK 200MHz，失败兜底 HSI */
    };

    /** @brief 采纳实际时钟状态的结果。 */
    struct AdoptResult
    {
        std::uint32_t previous_hclk; /**< 采纳前 HCLK，Hz */
        bool hse_pll_healthy;        /**< 采纳后 HSE-PLL 是否健康 */
    };

    static ClockTree &instance();

    /** @brief 按形态建立时钟树；幂等，失败落 HSI 兜底并置 last_error。 */
    void init(Config cfg);

    /** @brief 关闭本工程外设时钟、停 CSS、SYSCLK 稳定落回 HSI 后关 HSE。 */
    void deinit();

    /** @brief 软件复位，不返回。 */
    [[noreturn]] void reset();

    /** @brief 关中断、清 PFIC、停外设后跳转到 entry，不返回。 */
    [[noreturn]] void jump(std::uint32_t entry);

    /** @brief 读取复位原因（纯读，不清标志）。 */
    ResetCause reset_cause();

    /** @brief 读取 96 位唯一 ID，小端字节序，out 长度 ≥ 12。 */
    void uid(std::uint8_t out[12]);

    /** @brief 当前 HCLK，Hz（实测缓存值）。 */
    std::uint32_t hclk_hz() const;

    /** @brief 外设总线时钟，Hz。 */
    std::uint32_t pclk_hz(Bus bus) const;

    /** @brief 最近一次时钟配置结果；HSE 失败或停振失效期间为 ERR_IO。 */
    err_t last_error() const;

    /** @brief 供 hal::HseMonitor 状态机写入配置结果。 */
    void set_last_error(err_t error);

    /** @brief 是否已完成初始化。 */
    bool initialized() const;

    /** @brief 当前形态。 */
    Config config() const;

    /** @brief CTLR.CSSON 实际状态（读硬件）。 */
    bool css_enabled() const;

    /* ---- 以下为 hal::HseMonitor 状态机的窄时钟操作 seam（#28） ---- */

    /** @brief 一次完整恢复尝试：切 HSI → 重建 HSE-PLL；失败落回 HSI 并置 ERR_IO。 */
    bool rebuild_hse_pll();

    /** @brief 重建成功后采纳 200MHz 状态（缓存/时基/签名/CSS 武装）。 */
    void apply_hse_pll_200();

    /** @brief 短超时置 HSEON 等 HSERDY（单次重试探测，失败清 HSEON）。 */
    bool hse_start_and_wait();

    /** @brief 接受硬件实际时钟状态：解码/兜底/缓存/时基/签名，不抢写正常态寄存器。 */
    AdoptResult adopt_actual();

    /** @brief HSE 路径健康判据（HSEON/HSERDY/PLL 输入源，纯读）。 */
    bool hse_path_alive() const;

    /** @brief 当前时钟状态是否可解释（SWS 指向的源真的在跑，纯读）。 */
    bool state_ok() const;

    /** @brief 时钟树签名与已采纳快照是否一致（ISR 可调）。 */
    bool sig_matches() const;

    /** @brief SWS 是否指向 PLL。 */
    bool sws_pll() const;

    /** @brief HSE 路径健康且 SYSCLK 正跑在 HSE-PLL 上。 */
    bool hse_pll_healthy() const;

  private:
    ClockTree(); /* 定义于 hal_clock_tree_impl.cpp：频率缓存初值 CORE_HSI_HZ */

    friend class clock_detail::Access;

    Config config_{Config::HsePll200};
    bool initialized_{false};
    err_t last_error_{ERR_OK};
    std::uint32_t hclk_hz_{0U}; /**< HCLK 频率缓存（初值由构造函数置 CORE_HSI_HZ） */
    std::uint32_t pclk1_hz_{0U};
    std::uint32_t pclk2_hz_{0U};
    std::uint32_t sig0_{0U}; /**< 已采纳的 CFGR0 时钟字段快照（ISR 读，豁免见文件头） */
    std::uint32_t sig1_{0U}; /**< 已采纳的 CFGR2+CTLR 时钟字段快照（ISR 读） */
};

} // namespace hal
