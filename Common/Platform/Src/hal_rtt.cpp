/**
 * @file    hal_rtt.cpp
 * @brief   hal::Rtt 实现：SEGGER-RTT 兼容上行通道；契约见 hal_rtt.hpp
 *
 * 本文件实现契约 ①②③④；控制块与缓冲放 .noinit.rtt_cb / .noinit.rtt_buf，
 * 详见 docs/②架构契约/②接口契约.md §9.3
 */

#include "hal_rtt.hpp"

#include <cstdbool>
#include <cstddef>
#include <cstring>

#include "board_config.h"
#include "hal_irq.hpp"
#include "initcall.h"

#if BOARD_RTT_ENABLE

#define RTT_ID_STR ("SEGGER RTT") /**< 主机识别串，memcmp 范围含结尾 NUL */

/* 控制块布局（SEGGER RTT 兼容，48B：16 ID + 8 计数 + 24 上行描述）。
   原公开头 pl_rtt.h 已随 M6 类化删除，布局从此为实现私有。 */
constexpr std::uint32_t k_pl_rtt_cb_size = 48U;

struct RttRing
{
    const char *name;              /**< 缓冲名 "Up" */
    char *p_buffer;                /**< 上行数据区 */
    std::uint32_t size_of_buffer;  /**< 数据区字节数 */
    std::uint32_t wr_off;          /**< 写指针，仅目标写 */
    volatile std::uint32_t rd_off; /**< 读指针，主机写，目标只读 */
    std::uint32_t flags;           /**< 保留，恒 0 */
};

struct RttCb
{
    char id[16];            /**< 主机识别串 "SEGGER RTT" */
    std::uint32_t num_up;   /**< 上行缓冲数，恒 1 */
    std::uint32_t num_down; /**< 下行缓冲数，恒 0 */
    RttRing up[1];          /**< 上行缓冲描述 */
};

_Static_assert(BOARD_RTT_UP_SIZE > 0U, "BOARD_RTT_UP_SIZE must be greater than 0");
static_assert(sizeof(RttCb) == k_pl_rtt_cb_size, "RTT control block size mismatch");

/* 控制块与上行缓冲常驻 .noinit：软件复位不清零，崩溃现场复位后仍可读 */
__attribute__((section(".noinit.rtt_cb"), used)) static RttCb s_cb;
__attribute__((section(".noinit.rtt_buf"), used)) static char s_up_buf[BOARD_RTT_UP_SIZE];

static bool s_ready = false;
static std::uint32_t s_dropped = 0U;

/* 上电 RAM 内容不确定：以 ID 是否匹配判断控制块是否已建。
   匹配说明刚经历软件复位且现场需保留，不得重写计数与指针。
   但跨固件版本升级时 .noinit 里的旧缓冲指针会失效（布局变化），
   必须校验指针/尺寸与当前构建一致，否则重建控制块。 */
namespace
{

static bool cb_initialized(void)
{
    if (memcmp(s_cb.id, RTT_ID_STR, sizeof(RTT_ID_STR)) != 0)
    {
        return false;
    }
    if ((s_cb.num_up != 1U) || (s_cb.num_down != 0U))
    {
        return false;
    }
    if (s_cb.up[0].p_buffer != s_up_buf)
    {
        return false;
    }

    return s_cb.up[0].size_of_buffer == sizeof(s_up_buf);
}

} // namespace

namespace hal
{

void Rtt::init()
{
    RttRing *ring = &s_cb.up[0];
    std::uint32_t irq_state = 0U;

    if (cb_initialized())
    {
        s_ready = true;
        return;
    }

    irq_state = hal::Irq::save();
    memset(&s_cb, 0, sizeof(s_cb));
    memcpy(s_cb.id, RTT_ID_STR, sizeof(RTT_ID_STR));
    s_cb.num_up = 1U;
    s_cb.num_down = 0U;
    ring->name = "Up";
    ring->p_buffer = s_up_buf;
    ring->size_of_buffer = sizeof(s_up_buf);
    memset(s_up_buf, 0, sizeof(s_up_buf));
    hal::Irq::restore(irq_state);

    s_ready = true;
}

std::uint32_t Rtt::write(const void *buf, std::uint32_t len)
{
    RttRing *ring = &s_cb.up[0];
    const std::uint8_t *src = (const std::uint8_t *)buf;
    std::uint32_t wr = 0U;
    std::uint32_t rd = 0U;
    std::uint32_t used = 0U;
    std::uint32_t free = 0U;
    std::uint32_t irq_state = 0U;
    std::uint32_t i = 0U;

    if ((!s_ready) || (buf == NULL) || (len == 0U))
    {
        return 0U;
    }

    irq_state = hal::Irq::save();
    wr = ring->wr_off;
    rd = ring->rd_off;
    used = (wr - rd) % ring->size_of_buffer;
    free = ring->size_of_buffer - 1U - used;
    if (len > free)
    {
        s_dropped += len - free;
        len = free;
    }
    for (i = 0U; i < len; i++)
    {
        ring->p_buffer[wr] = static_cast<char>(src[i]);
        wr++;
        if (wr >= ring->size_of_buffer)
        {
            wr = 0U;
        }
    }
    /* 数据先于 WrOff 对主机可见：fence 禁止重排，主机读到新 WrOff 前必已见数据 */
    __asm__ volatile("fence rw, rw" ::: "memory");
    ring->wr_off = wr;
    hal::Irq::restore(irq_state);

    return len;
}

std::uint32_t Rtt::dropped()
{
    return s_dropped;
}

std::uint32_t Rtt::free()
{
    RttRing *ring = &s_cb.up[0];
    std::uint32_t used = 0U;
    std::uint32_t irq_state = 0U;

    if (!s_ready)
    {
        return 0U;
    }

    irq_state = hal::Irq::save();
    used = (ring->wr_off - ring->rd_off) % ring->size_of_buffer;
    hal::Irq::restore(irq_state);

    return ring->size_of_buffer - 1U - used;
}

} // namespace hal

/* 类静态成员不能直接进 initcall 宏（:: 无法拼接符号名）：用文件级垫片转发 */
static void hal_rtt_initcall(void)
{
    hal::Rtt::init();
}

hw_pl_initcall(hal_rtt_initcall);

#else /* BOARD_RTT_ENABLE == 0：不产生控制块，接口退化为空操作 */

namespace hal
{

void Rtt::init()
{
}

std::uint32_t Rtt::write(const void *buf, std::uint32_t len)
{
    (void)buf;
    (void)len;

    return 0U;
}

std::uint32_t Rtt::dropped()
{
    return 0U;
}

std::uint32_t Rtt::free()
{
    return 0U;
}

} // namespace hal

#endif
