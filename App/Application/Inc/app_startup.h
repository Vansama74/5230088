/**
 * @file    app_startup.h
 * @brief   App 启动编排类：全链路启动（QK 单栈骨架，docs/②架构契约/①架构与总规划.md §3.3）
 *
 * 编排顺序（顺序即契约，docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §3.7）：
 *   pl_sys_init → Tick → 首启喂狗 → gpio → hw initcall → app_qp_init →
 *   横幅 → Fault 上报 → CRC 自检 → dev_eth_start（QK 未运行，TIM6 忙等）→
 *   sw initcall（AO 启动，含 IWDG）→ QF::run（永不返回）。
 */

#pragma once

namespace app {

/** @brief 启动编排：main 只调 instance().run()，全部顺序收在此处。 */
class Startup final {
public:
    static Startup &instance();

    /** @brief 全链路启动，永不返回（内部结束于 QP::QF::run()）。 */
    void run();

    /** @brief Q_onError 门控：AO 全部启动后为 true（原 app_ao_ready 全局）。 */
    static bool ao_ready();

    /** @brief AO 启动编排（sw initcall）完成后置位门控。 */
    static void mark_ao_ready();

private:
    static volatile bool s_ao_ready;
};

} // namespace app
