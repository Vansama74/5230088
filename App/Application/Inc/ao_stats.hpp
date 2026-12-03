/**
 * @file    ao_stats.hpp
 * @brief   AO 事件统计与轻量追踪环（docs/09 §3.6 v1、docs/10 §1.2/§1.3）
 *
 * 契约：① 计数只在任务/ISR 内做整数累加，不阻塞；② 事件池分配失败与队列
 * 投递失败分别计数，绝不重试；③ 追踪环固定 64 条，覆盖式记录，DiagAO 按需
 * 转储；④ 提供事件分配/投递的统一入口，避免各 AO 重复写丢弃分支。
 */

#pragma once

#include <cstddef>
#include <cstdint>

#include "ao_events.hpp"
#include "qp_port.hpp"

namespace ao {

namespace stats {

/** @brief 清零全部计数与队列水位（启动时一次）。 */
void init();

/** @brief 记录某 AO 的队列深度（start_ao 时调用）。 */
void set_queue_len(ao_evt::AoId id, std::uint16_t len);

/** @brief 事件池分配失败（按载荷尺寸归入 16/48/160 池）。 */
void pool_drop(std::size_t evt_size);

/** @brief 投递成功：in-flight++ 并更新队列高水位。 */
void posted(ao_evt::AoId dst);

/** @brief AO 取出事件：in-flight--。 */
void dispatched(ao_evt::AoId dst);

/** @brief 队列满/投递失败。 */
void queue_drop(ao_evt::AoId dst);

/** @brief 周期汇总日志（DiagAO 10s 调用）。 */
void dump();

} // namespace stats

namespace trace {

/** @brief 记录一次跨 AO 投递（任务上下文；内部临界区）。 */
void record(ao_evt::AoId src, ao_evt::AoId dst, QP::QSignal sig);

/** @brief 转储追踪环（DiagAO 收到 SIG_TRACE_DUMP 时调用）。 */
void dump();

/** @brief 清空追踪环。 */
void reset();

} // namespace trace

/** @brief 统一的事件分配入口：池满时计数并返回 nullptr。
 *  必须用 Q_NEW_X(margin=0)：Q_NEW 的 NO_MARGIN 在池耗尽时会触发
 *  QP 断言 qf_dyn:630，而不是软失败。 */
template <typename EvtT>
inline EvtT *new_evt(QP::QSignal sig)
{
    EvtT *e = Q_NEW_X(EvtT, 0U, sig);

    if (e == nullptr) {
        stats::pool_drop(sizeof(EvtT));
    }

    return e;
}

/**
 * @brief 统一的投递入口：成功计数/追踪，失败回收并计数，绝不重试。
 * @param src 发送方（追踪用）
 * @param dst_id 接收方编号（统计/追踪用）
 * @param dst 接收方对象
 * @param e 事件（所有权随投递转移；失败时函数内回收）
 * @return true=已入队
 */
inline bool post(ao_evt::AoId src, ao_evt::AoId dst_id, QP::QActive &dst,
                 QP::QEvt const *e, std::uint_fast16_t margin = 1U)
{
    const QP::QSignal sig = e->sig; /* 投递后所有权转移，先取值再 post */

    if (dst.postx_(e, margin, nullptr)) {
        stats::posted(dst_id);
        trace::record(src, dst_id, sig);
        return true;
    }

    stats::queue_drop(dst_id);
    QP::QF::gc(e);
    return false;
}

} // namespace ao
