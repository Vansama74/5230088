/**
 * @file    ao_stats.cpp
 * @brief   AO 事件统计与轻量追踪环：实现见 ao_stats.hpp
 */

#include "ao_stats.hpp"
#include "ao_pool.hpp"

#include <cstddef>
#include <cstdint>

#include "hal_log.hpp"
#include "hal_tick.hpp"

namespace ao {
namespace {

constexpr std::uint8_t k_ao_count = 5U;
constexpr std::uint32_t k_trace_len = 64U;
constexpr std::uint32_t k_trace_dump_max = 32U;

struct AoCounters {
    std::uint32_t post_ok;
    std::uint32_t queue_drop;
    std::uint16_t inflight;
    std::uint16_t queue_hw;
    std::uint16_t queue_len;
};

AoCounters s_ao[k_ao_count];
std::uint32_t s_pool_drop[3];

/* 追踪环：src/dst/sig + 时间；覆盖式。 */
struct TraceRec {
    std::uint32_t ms;
    std::uint16_t sig;
    std::uint8_t  src;
    std::uint8_t  dst;
};

TraceRec s_trace[k_trace_len];
std::uint32_t s_trace_head;
std::uint32_t s_trace_count;

std::uint8_t ao_index(ao_evt::AoId id)
{
    const auto v = static_cast<std::uint8_t>(id);

    return (v < k_ao_count) ? v : static_cast<std::uint8_t>(k_ao_count - 1U);
}

char ao_char(ao_evt::AoId id)
{
    static const char k_names[k_ao_count] = {'S', 'L', 'T', 'N', 'D'};

    return k_names[ao_index(id)];
}

} // namespace

namespace stats {

void init()
{
    for (std::uint8_t i = 0U; i < k_ao_count; i++) {
        s_ao[i] = AoCounters{0U, 0U, 0U, 0U, 0U};
    }
    for (std::uint8_t i = 0U; i < 3U; i++) {
        s_pool_drop[i] = 0U;
    }
}

void set_queue_len(ao_evt::AoId id, std::uint16_t len)
{
    s_ao[ao_index(id)].queue_len = len;
}

void pool_drop(std::size_t evt_size)
{
    std::uint8_t idx = 0U;

    if (evt_size > ao::pool::k_medium_evt_size) {
        idx = 2U;
    }
    else if (evt_size > ao::pool::k_small_evt_size) {
        idx = 1U;
    }

    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    s_pool_drop[idx]++;
    QF_CRIT_EXIT();
}

void posted(ao_evt::AoId dst)
{
    AoCounters &c = s_ao[ao_index(dst)];

    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    c.post_ok++;
    if (c.inflight < 0xFFFFU) {
        c.inflight++;
        if (c.inflight > c.queue_hw) {
            c.queue_hw = c.inflight;
        }
    }
    QF_CRIT_EXIT();
}

void dispatched(ao_evt::AoId dst)
{
    AoCounters &c = s_ao[ao_index(dst)];

    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    if (c.inflight > 0U) {
        c.inflight--;
    }
    QF_CRIT_EXIT();
}

void queue_drop(ao_evt::AoId dst)
{
    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    s_ao[ao_index(dst)].queue_drop++;
    QF_CRIT_EXIT();
}

void dump()
{
    hal::Log::write(hal::Log::Level::Info, "stat", "pool %lu %lu %lu", (unsigned long)s_pool_drop[0],
           (unsigned long)s_pool_drop[1], (unsigned long)s_pool_drop[2]);
    hal::Log::write(hal::Log::Level::Info, "stat", "qdrop S%lu L%lu T%lu N%lu D%lu",
           (unsigned long)s_ao[0].queue_drop, (unsigned long)s_ao[1].queue_drop,
           (unsigned long)s_ao[2].queue_drop, (unsigned long)s_ao[3].queue_drop,
           (unsigned long)s_ao[4].queue_drop);
    hal::Log::write(hal::Log::Level::Info, "stat", "qhw S%u/%u L%u/%u T%u/%u N%u/%u D%u/%u",
           (unsigned)s_ao[0].queue_hw, (unsigned)s_ao[0].queue_len,
           (unsigned)s_ao[1].queue_hw, (unsigned)s_ao[1].queue_len,
           (unsigned)s_ao[2].queue_hw, (unsigned)s_ao[2].queue_len,
           (unsigned)s_ao[3].queue_hw, (unsigned)s_ao[3].queue_len,
           (unsigned)s_ao[4].queue_hw, (unsigned)s_ao[4].queue_len);
}

} // namespace stats

namespace trace {

void record(ao_evt::AoId src, ao_evt::AoId dst, QP::QSignal sig)
{
    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    TraceRec &r = s_trace[s_trace_head];
    r.ms = hal::Tick::ms();
    r.sig = static_cast<std::uint16_t>(sig);
    r.src = static_cast<std::uint8_t>(src);
    r.dst = static_cast<std::uint8_t>(dst);
    s_trace_head = (s_trace_head + 1U) % k_trace_len;
    if (s_trace_count < k_trace_len) {
        s_trace_count++;
    }
    QF_CRIT_EXIT();
}

void dump()
{
    std::uint32_t head = 0U;
    std::uint32_t count = 0U;
    std::uint32_t n = 0U;

    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    head = s_trace_head;
    count = s_trace_count;
    QF_CRIT_EXIT();

    if (count > k_trace_dump_max) {
        count = k_trace_dump_max; /* 只转储最近 32 条，避免刷屏 */
    }
    hal::Log::write(hal::Log::Level::Info, "trace", "ring %lu", (unsigned long)s_trace_count);

    for (std::uint32_t i = count; i > 0U; i--) {
        const std::uint32_t idx = (head + k_trace_len - i) % k_trace_len;
        const TraceRec &r = s_trace[idx];

        hal::Log::write(hal::Log::Level::Info, "trace", "%lu %c>%c %04x", (unsigned long)r.ms,
               ao_char(static_cast<ao_evt::AoId>(r.src)),
               ao_char(static_cast<ao_evt::AoId>(r.dst)),
               (unsigned)r.sig);
        n++;
    }
    if (n == 0U) {
        hal::Log::write(hal::Log::Level::Info, "trace", "empty");
    }
}

void reset()
{
    QF_CRIT_STAT
    QF_CRIT_ENTRY();
    s_trace_head = 0U;
    s_trace_count = 0U;
    QF_CRIT_EXIT();
}

} // namespace trace
} // namespace ao
