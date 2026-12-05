/**
 * @file    ao_stats.cpp
 * @brief   ao::Stats 实现：AO 事件统计与轻量追踪环；契约见 ao_stats.hpp
 *
 * M8-c：ao::stats/ao::trace 命名空间函数退役，文件级全局数组
 * 收为类成员（docs/②架构契约/①架构与总规划.md §3.4）。
 */

#include "ao_stats.hpp"
#include "ao_pool.hpp"

#include <cstddef>
#include <cstdint>

#include "hal_log.hpp"
#include "hal_tick.hpp"

namespace ao
{
namespace
{

constexpr std::uint32_t k_trace_dump_max = 32U;

} // namespace

std::uint8_t Stats::index(ao_evt::AoId id)
{
    const auto v = static_cast<std::uint8_t>(id);

    return (v < k_ao_count_) ? v : static_cast<std::uint8_t>(k_ao_count_ - 1U);
}

char Stats::name_char(ao_evt::AoId id)
{
    static const char k_names[k_ao_count_] = {'S', 'L', 'T', 'N', 'D'};

    return k_names[index(id)];
}

Stats &Stats::instance()
{
    static Stats inst;
    return inst;
}

void Stats::init()
{
    for (std::uint8_t i = 0U; i < Stats::k_ao_count_; i++)
    {
        counters_[i] = Stats::Counter{0U, 0U, 0U, 0U, 0U};
    }
    for (std::uint8_t i = 0U; i < 3U; i++)
    {
        pool_drops_[i] = 0U;
    }
}

void Stats::set_queue_len(ao_evt::AoId id, std::uint16_t len)
{
    counters_[index(id)].queue_len = len;
}

void Stats::pool_drop(std::size_t evt_size)
{
    std::uint8_t idx = 0U;

    if (evt_size > ao::pool::k_medium_evt_size)
    {
        idx = 2U;
    }
    else if (evt_size > ao::pool::k_small_evt_size)
    {
        idx = 1U;
    }

    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    pool_drops_[idx]++;
    QF_CRIT_EXIT();
}

void Stats::posted(ao_evt::AoId dst)
{
    Stats::Counter &c = counters_[index(dst)];

    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    c.post_ok++;
    if (c.inflight < 0xFFFFU)
    {
        c.inflight++;
        if (c.inflight > c.queue_hw)
        {
            c.queue_hw = c.inflight;
        }
    }
    QF_CRIT_EXIT();
}

void Stats::dispatched(ao_evt::AoId dst)
{
    Stats::Counter &c = counters_[index(dst)];

    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    if (c.inflight > 0U)
    {
        c.inflight--;
    }
    QF_CRIT_EXIT();
}

void Stats::queue_drop(ao_evt::AoId dst)
{
    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    counters_[index(dst)].queue_drop++;
    QF_CRIT_EXIT();
}

void Stats::dump()
{
    hal::Log::write(hal::Log::Level::Info, "stat", "pool %lu %lu %lu", (unsigned long)pool_drops_[0],
                    (unsigned long)pool_drops_[1], (unsigned long)pool_drops_[2]);
    hal::Log::write(hal::Log::Level::Info, "stat", "qdrop S%lu L%lu T%lu N%lu D%lu",
                    (unsigned long)counters_[0].queue_drop, (unsigned long)counters_[1].queue_drop,
                    (unsigned long)counters_[2].queue_drop, (unsigned long)counters_[3].queue_drop,
                    (unsigned long)counters_[4].queue_drop);
    hal::Log::write(hal::Log::Level::Info, "stat", "qhw S%u/%u L%u/%u T%u/%u N%u/%u D%u/%u",
                    (unsigned)counters_[0].queue_hw, (unsigned)counters_[0].queue_len, (unsigned)counters_[1].queue_hw,
                    (unsigned)counters_[1].queue_len, (unsigned)counters_[2].queue_hw, (unsigned)counters_[2].queue_len,
                    (unsigned)counters_[3].queue_hw, (unsigned)counters_[3].queue_len, (unsigned)counters_[4].queue_hw,
                    (unsigned)counters_[4].queue_len);
}

void Stats::trace_record(ao_evt::AoId src, ao_evt::AoId dst, QP::QSignal sig)
{
    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    Stats::TraceRec &r = trace_[trace_head_];
    r.ms = hal::Tick::ms();
    r.sig = static_cast<std::uint16_t>(sig);
    r.src = static_cast<std::uint8_t>(src);
    r.dst = static_cast<std::uint8_t>(dst);
    trace_head_ = (trace_head_ + 1U) % Stats::k_trace_len_;
    if (trace_count_ < Stats::k_trace_len_)
    {
        trace_count_++;
    }
    QF_CRIT_EXIT();
}

void Stats::trace_dump()
{
    std::uint32_t head = 0U;
    std::uint32_t count = 0U;
    std::uint32_t n = 0U;

    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    head = trace_head_;
    count = trace_count_;
    QF_CRIT_EXIT();

    if (count > k_trace_dump_max)
    {
        count = k_trace_dump_max; /* 只转储最近 32 条，避免刷屏 */
    }
    hal::Log::write(hal::Log::Level::Info, "trace", "ring %lu", (unsigned long)trace_count_);

    for (std::uint32_t i = count; i > 0U; i--)
    {
        const std::uint32_t idx = (head + Stats::k_trace_len_ - i) % Stats::k_trace_len_;
        const Stats::TraceRec &r = trace_[idx];

        hal::Log::write(hal::Log::Level::Info, "trace", "%lu %c>%c %04x", (unsigned long)r.ms,
                        name_char(static_cast<ao_evt::AoId>(r.src)), name_char(static_cast<ao_evt::AoId>(r.dst)),
                        (unsigned)r.sig);
        n++;
    }
    if (n == 0U)
    {
        hal::Log::write(hal::Log::Level::Info, "trace", "empty");
    }
}

void Stats::trace_reset()
{
    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    trace_head_ = 0U;
    trace_count_ = 0U;
    QF_CRIT_EXIT();
}

} // namespace ao
