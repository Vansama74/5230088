/**
 * @file    app_diag_ao.h
 * @brief   DiagAO：心跳汇总与看门狗所有者（M3-2）
 *
 * 契约（改错静默致现场故障）：① IWDG 只由 DiagAO 启动并喂狗；② 各 AO 每 1s 投递
 * SIG_HEARTBEAT（载荷 src + 栈余量）；Supervisor/Led/Test/Net 任一源超过 3s
 * 未更新即停喂，5s 后硬件复位；③ DiagAO 自身卡死同样停喂——看门狗语义与
 * 裸机 compat_task 喂狗等价；④ 10s 周期汇总心跳/栈/池/队列丢弃，不阻塞；
 * ⑤ SIG_ASSERT 记录现场后复位；SIG_TRACE_DUMP 转储事件追踪环。
 */

#pragma once

#include "ao_base.hpp"
#include "qp_port.hpp"

namespace app {

/** @brief DiagAO 单例。 */
class DiagAO final : public AoBase {
public:
    static DiagAO &instance();

    /** @brief 激活 AO（QK 单栈）并启动 IWDG（由 ao_boot 最后调用）。 */
    static void start_ao();

private:
    DiagAO();
    Q_STATE_DECL(initial);
    Q_STATE_DECL(running);

    QP::QTimeEvt tick_;
    std::uint32_t start_ms_{0U};
    std::uint32_t last_ms_[5]{};    /**< 按 AoId 索引的心跳时刻 */
    std::uint32_t log_ticks_{0U};
};

} // namespace app
