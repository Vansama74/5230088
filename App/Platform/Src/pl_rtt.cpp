/**
 * @file    pl_rtt.cpp
 * @brief   SEGGER-RTT 兼容上行通道实现；契约见 pl_rtt.h
 *
 * 本文件实现契约 ①②③④；控制块与缓冲放 .noinit.rtt_cb / .noinit.rtt_buf，
 * 固定符号 _pl_rtt_cb 由链接脚本 PROVIDE。详见 docs/02_HAL_BSP接口设计.md §9.3
 */

#include "pl_rtt.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "board_config.h"
#include "initcall.h"
#include "pl_irq.h"

#if BOARD_RTT_ENABLE

#define RTT_ID_STR ("SEGGER RTT")   /**< 主机识别串，memcmp 范围含结尾 NUL */

_Static_assert(BOARD_RTT_UP_SIZE > 0U, "BOARD_RTT_UP_SIZE must be greater than 0");
_Static_assert(sizeof(pl_rtt_cb_t) == PL_RTT_CB_SIZE, "RTT control block size mismatch");

/* 控制块与上行缓冲常驻 .noinit：软件复位不清零，崩溃现场复位后仍可读 */
__attribute__((section(".noinit.rtt_cb"), used)) static pl_rtt_cb_t s_cb;
__attribute__((section(".noinit.rtt_buf"), used)) static char s_up_buf[BOARD_RTT_UP_SIZE];

static bool s_ready = false;
static uint32_t s_dropped = 0U;

/* 上电 RAM 内容不确定：以 ID 是否匹配判断控制块是否已建。
   匹配说明刚经历软件复位且现场需保留，不得重写计数与指针。
   但跨固件版本升级时 .noinit 里的旧缓冲指针会失效（布局变化），
   必须校验指针/尺寸与当前构建一致，否则重建控制块。 */
static bool cb_initialized(void)
{
    if (memcmp(s_cb.id, RTT_ID_STR, sizeof(RTT_ID_STR)) != 0) {
        return false;
    }
    if ((s_cb.num_up != 1U) || (s_cb.num_down != 0U)) {
        return false;
    }
    if (s_cb.up[0].p_buffer != s_up_buf) {
        return false;
    }

    return s_cb.up[0].size_of_buffer == sizeof(s_up_buf);
}

void pl_rtt_init(void)
{
    pl_rtt_ring_t *ring = &s_cb.up[0];
    uint32_t irq_state = 0U;

    if (cb_initialized()) {
        s_ready = true;
        return;
    }

    irq_state = pl_irq_save();
    memset(&s_cb, 0, sizeof(s_cb));
    memcpy(s_cb.id, RTT_ID_STR, sizeof(RTT_ID_STR));
    s_cb.num_up = 1U;
    s_cb.num_down = 0U;
    ring->name = "Up";
    ring->p_buffer = s_up_buf;
    ring->size_of_buffer = sizeof(s_up_buf);
    memset(s_up_buf, 0, sizeof(s_up_buf));
    pl_irq_restore(irq_state);

    s_ready = true;
}

uint32_t pl_rtt_write(const void *buf, uint32_t len)
{
    pl_rtt_ring_t *ring = &s_cb.up[0];
    const uint8_t *src = (const uint8_t *)buf;
    uint32_t wr = 0U;
    uint32_t rd = 0U;
    uint32_t used = 0U;
    uint32_t free = 0U;
    uint32_t irq_state = 0U;
    uint32_t i = 0U;

    if ((!s_ready) || (buf == NULL) || (len == 0U)) {
        return 0U;
    }

    irq_state = pl_irq_save();
    wr = ring->wr_off;
    rd = ring->rd_off;
    used = (wr - rd) % ring->size_of_buffer;
    free = ring->size_of_buffer - 1U - used;
    if (len > free) {
        s_dropped += len - free;
        len = free;
    }
    for (i = 0U; i < len; i++) {
        ring->p_buffer[wr] = (char)src[i];
        wr++;
        if (wr >= ring->size_of_buffer) {
            wr = 0U;
        }
    }
    /* 数据先于 WrOff 对主机可见：fence 禁止重排，主机读到新 WrOff 前必已见数据 */
    __asm__ volatile("fence rw, rw" ::: "memory");
    ring->wr_off = wr;
    pl_irq_restore(irq_state);

    return len;
}

uint32_t pl_rtt_dropped(void)
{
    return s_dropped;
}

uint32_t pl_rtt_free(void)
{
    pl_rtt_ring_t *ring = &s_cb.up[0];
    uint32_t used = 0U;
    uint32_t irq_state = 0U;

    if (!s_ready) {
        return 0U;
    }

    irq_state = pl_irq_save();
    used = (ring->wr_off - ring->rd_off) % ring->size_of_buffer;
    pl_irq_restore(irq_state);

    return ring->size_of_buffer - 1U - used;
}

hw_pl_initcall(pl_rtt_init);

#else /* BOARD_RTT_ENABLE == 0：不产生控制块，接口退化为空操作 */

void pl_rtt_init(void)
{
}

uint32_t pl_rtt_write(const void *buf, uint32_t len)
{
    (void)buf;
    (void)len;

    return 0U;
}

uint32_t pl_rtt_dropped(void)
{
    return 0U;
}

uint32_t pl_rtt_free(void)
{
    return 0U;
}

#endif
