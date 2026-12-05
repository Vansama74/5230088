/**
 * @file    hal_log.cpp
 * @brief   hal::Log 实现：按 PL_LOG_SINK 写 UART/RTT；契约见 hal_log.hpp
 *
 * 本文件实现契约 ①②③④；详见 docs/②架构契约/②接口契约.md §9.1
 */

#include "hal_log.hpp"

#include <cstdarg>
#include <cstdbool>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "board_config.h"
#include "hal_rtt.hpp"
#include "hal_usart.hpp"
#include "initcall.h"

namespace
{

constexpr std::uint32_t k_log_prefix_chars = 3U; /**< "E[]" 固定 3 字符 */
constexpr std::uint32_t k_log_tag_chars = 8U;    /**< 标签上限，超出截断 */
constexpr const char *k_log_eol = "\r\n";
constexpr std::uint32_t k_log_eol_len = 2U;
constexpr std::uint32_t k_log_isr_line_max = 32U; /**< ISR 事件行 "W[xx] xxxxxxxx xxxxxxxx\r\n" */
constexpr std::uint32_t k_log_isr_ring_size = 8U; /**< ISR 事件环容量，UART 通道用 */

#if ((PL_LOG_SINK == 1) || (PL_LOG_SINK == 2)) && (!BOARD_RTT_ENABLE)
#error "PL_LOG_SINK includes RTT but BOARD_RTT_ENABLE is 0"
#endif

struct LogIsrEvt
{
    std::uint8_t tag_id;
    std::uint32_t v1;
    std::uint32_t v2;
};

hal::Log::Level s_level = static_cast<hal::Log::Level>(PL_LOG_LEVEL);
std::uint32_t s_dropped = 0U;
bool s_ready = false;
#if (PL_LOG_SINK == 0) || (PL_LOG_SINK == 2)
LogIsrEvt s_isr_ring[k_log_isr_ring_size];
volatile std::uint32_t s_isr_head = 0U; /* 只 ISR 写，任务读 */
volatile std::uint32_t s_isr_tail = 0U; /* 只任务写，ISR 读 */
#endif

char level_char(hal::Log::Level lvl)
{
    switch (lvl)
    {
    case hal::Log::Level::Err:
        return 'E';
    case hal::Log::Level::Warn:
        return 'W';
    case hal::Log::Level::Info:
        return 'I';
    case hal::Log::Level::Dbg:
        return 'D';
    default:
        return '?';
    }
}

/* 按 PL_LOG_SINK 输出一条完整行；UART 环满丢弃，RTT 截断丢弃并计数 */
void sink_write(const char *buf, std::uint32_t len)
{
#if (PL_LOG_SINK == 0) || (PL_LOG_SINK == 2)
    if (hal::Usart<1>::instance().write(buf, len) != ERR_OK)
    {
        s_dropped++;
    }
#endif
#if (PL_LOG_SINK == 1) || (PL_LOG_SINK == 2)
    /* ------ RTT begin: 上行直写，截断计入丢弃 ------ */
    if (hal::Rtt::write(buf, len) != len)
    {
        s_dropped++;
    }
    /* ------ RTT end ------ */
#endif
}

/* 手写十六进制格式化：ISR 内禁用 snprintf，输出 "W[xx] v1 v2\r\n" */
std::uint32_t isr_line_build(char *dst, std::uint8_t tag_id, std::uint32_t v1, std::uint32_t v2)
{
    static const char k_hex[] = "0123456789abcdef";
    std::uint32_t pos = 0U;
    std::uint32_t i = 0U;

    dst[pos++] = 'W';
    dst[pos++] = '[';
    dst[pos++] = k_hex[tag_id >> 4];
    dst[pos++] = k_hex[tag_id & 0x0FU];
    dst[pos++] = ']';
    dst[pos++] = ' ';
    for (i = 0U; i < 8U; i++)
    {
        dst[pos++] = k_hex[(v1 >> ((7U - i) * 4U)) & 0x0FU];
    }
    dst[pos++] = ' ';
    for (i = 0U; i < 8U; i++)
    {
        dst[pos++] = k_hex[(v2 >> ((7U - i) * 4U)) & 0x0FU];
    }
    dst[pos++] = '\r';
    dst[pos++] = '\n';

    return pos;
}

} // namespace

namespace hal
{

void Log::init()
{
#if (PL_LOG_SINK == 0) || (PL_LOG_SINK == 2)
    hal::Usart<1>::instance().init();
#endif
#if (PL_LOG_SINK == 1) || (PL_LOG_SINK == 2)
    /* ------ RTT begin: 控制块初始化（.noinit，软复位保留现场） ------ */
    hal::Rtt::init();
    /* ------ RTT end ------ */
#endif
    s_ready = true;
}

void Log::write(Level lvl, const char *tag, const char *fmt, ...)
{
    char buf[k_buf_size];
    const char *name = (tag == nullptr) ? "?" : tag;
    va_list ap;
    int prefix_len = 0;
    int body_len = 0;
    int total_len = 0;
    std::uint32_t name_len = 0U;

    if ((lvl == Level::None) || (static_cast<std::uint8_t>(lvl) > static_cast<std::uint8_t>(s_level)) ||
        (fmt == nullptr) || (!s_ready))
    {
        return;
    }

    name_len = static_cast<std::uint32_t>(strlen(name));
    if (name_len > k_log_tag_chars)
    {
        name_len = k_log_tag_chars;
    }

    prefix_len = snprintf(buf, sizeof(buf), "%c[%.*s] ", level_char(lvl), static_cast<int>(name_len), name);
    if ((prefix_len < 0) || (prefix_len >= static_cast<int>(sizeof(buf))))
    {
        s_dropped++;
        return;
    }

    va_start(ap, fmt);
    body_len = vsnprintf(&buf[prefix_len], sizeof(buf) - static_cast<size_t>(prefix_len), fmt, ap);
    va_end(ap);
    if (body_len < 0)
    {
        s_dropped++;
        return;
    }

    total_len = prefix_len + body_len;
    if (total_len > (static_cast<int>(sizeof(buf)) - static_cast<int>(k_log_eol_len) - 1))
    {
        total_len = static_cast<int>(sizeof(buf)) - static_cast<int>(k_log_eol_len) - 1;
    }
    (void)memcpy(&buf[total_len], k_log_eol, k_log_eol_len);
    total_len += static_cast<int>(k_log_eol_len);

    sink_write(buf, static_cast<std::uint32_t>(total_len));
}

void Log::isr(std::uint8_t tag_id, std::uint32_t v1, std::uint32_t v2)
{
#if (PL_LOG_SINK == 1) || (PL_LOG_SINK == 2)
    /* ------ RTT begin: ISR 直写；PFIC 不嵌套，静态行缓冲可安全复用 ------ */
    static char line[k_log_isr_line_max];
    std::uint32_t len = isr_line_build(line, tag_id, v1, v2);

    /* RTT 通道 ISR 可写：直写，截断计入丢弃 */
    if (hal::Rtt::write(line, len) != len)
    {
        s_dropped++;
    }
    /* ------ RTT end ------ */
#endif
#if (PL_LOG_SINK == 0) || (PL_LOG_SINK == 2)
    /* UART 通道不可 ISR 写：入环（单生产者/单消费者），由主循环 poll 输出 */
    {
        std::uint32_t head = s_isr_head;
        std::uint32_t next = (head + 1U) % k_log_isr_ring_size;

        if (next != s_isr_tail)
        {
            s_isr_ring[head].tag_id = tag_id;
            s_isr_ring[head].v1 = v1;
            s_isr_ring[head].v2 = v2;
            s_isr_head = next;
        }
        else
        {
            s_dropped++;
        }
    }
#endif
}

void Log::poll()
{
#if (PL_LOG_SINK == 0) || (PL_LOG_SINK == 2)
    /* 出环直接写 UART（任务上下文）；sink=2 时 RTT 已在 ISR 直写，避免双发 */
    while (s_isr_tail != s_isr_head)
    {
        LogIsrEvt evt = s_isr_ring[s_isr_tail];
        char line[k_log_isr_line_max];
        std::uint32_t len = isr_line_build(line, evt.tag_id, evt.v1, evt.v2);

        if (hal::Usart<1>::instance().write(line, len) != ERR_OK)
        {
            s_dropped++;
        }
        s_isr_tail = (s_isr_tail + 1U) % k_log_isr_ring_size;
    }
#else
    /* RTT 单通道：ISR 事件已直写，无队可出 */
#endif
}

void Log::set_level(Level lvl)
{
    if (static_cast<std::uint8_t>(lvl) > static_cast<std::uint8_t>(Level::Dbg))
    {
        lvl = Level::Dbg;
    }

    s_level = lvl;
}

Log::Level Log::level()
{
    return s_level;
}

std::uint32_t Log::dropped()
{
    return s_dropped;
}

} // namespace hal

/* 类静态成员不能直接进 initcall 宏（:: 无法拼接符号名）：用文件级垫片转发 */
static void hal_log_initcall(void)
{
    hal::Log::init();
}

hw_pl_initcall(hal_log_initcall);
