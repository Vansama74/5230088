/**
 * @file    ao_stats.hpp
 * @brief   AO 事件统计与轻量追踪环类（docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §3.6 v1、docs/②架构契约/②接口契约.md（附录卷 II） §1.2/§1.3、docs/②架构契约/①架构与总规划.md §3.4）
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

namespace ao
{

/** @brief AO 事件统计与追踪环（单例，静态实例 + 显式 init）。 */
class Stats final
{
  public:
    static Stats &instance();

    /** @brief 清零全部计数与队列水位（AO 启动编排先于任何 AO 创建调用）。 */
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

    /** @brief 记录一次跨 AO 投递（任务上下文；内部临界区）。 */
    void trace_record(ao_evt::AoId src, ao_evt::AoId dst, QP::QSignal sig);

    /** @brief 转储追踪环（DiagAO 收到 SIG_TRACE_DUMP 时调用）。 */
    void trace_dump();

    /** @brief 清空追踪环。 */
    void trace_reset();

  private:
    Stats() = default;

    /** @brief AoId → 计数数组下标（越界归并到末位）。 */
    static std::uint8_t index(ao_evt::AoId id);

    /** @brief AoId → 单字符名（追踪环转储用）。 */
    static char name_char(ao_evt::AoId id);

    static constexpr std::uint8_t k_ao_count_ = 5U;
    static constexpr std::uint32_t k_trace_len_ = 64U;

    struct Counter
    {
        std::uint32_t post_ok;
        std::uint32_t queue_drop;
        std::uint16_t inflight;
        std::uint16_t queue_hw;
        std::uint16_t queue_len;
    };

    /* 追踪环记录：src/dst/sig + 时间；覆盖式。 */
    struct TraceRec
    {
        std::uint32_t ms;
        std::uint16_t sig;
        std::uint8_t src;
        std::uint8_t dst;
    };

    Counter counters_[k_ao_count_];
    std::uint32_t pool_drops_[3];
    TraceRec trace_[k_trace_len_];
    std::uint32_t trace_head_ = 0U;
    std::uint32_t trace_count_ = 0U;
};

/** @brief 统一的事件分配入口：池满时计数并返回 nullptr。
 *  必须用 Q_NEW_X(margin=0)：Q_NEW 的 NO_MARGIN 在池耗尽时会触发
 *  QP 断言 qf_dyn:630，而不是软失败。 */
template <typename EvtT> inline EvtT *new_evt(QP::QSignal sig)
{
    EvtT *e = Q_NEW_X(EvtT, 0U, sig);

    if (e == nullptr)
    {
        Stats::instance().pool_drop(sizeof(EvtT));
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
inline bool post(ao_evt::AoId src, ao_evt::AoId dst_id, QP::QActive &dst, QP::QEvt const *e,
                 std::uint_fast16_t margin = 1U)
{
    const QP::QSignal sig = e->sig; /* 投递后所有权转移，先取值再 post */

    if (dst.postx_(e, margin, nullptr))
    {
        Stats::instance().posted(dst_id);
        Stats::instance().trace_record(src, dst_id, sig);
        return true;
    }

    Stats::instance().queue_drop(dst_id);
    QP::QF::gc(e);
    return false;
}

} // namespace ao
