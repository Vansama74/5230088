/**
 * @file    hal_flash.cpp
 * @brief   hal::Flash 实现：4KB 扇区擦除、256B 页编程与回读校验；契约见 hal_flash.hpp
 *
 * 详见 docs/②架构契约/②接口契约.md §2.1
 */

#include "hal_flash.hpp"

#include <cstddef>

#include "ch32v4x7.h"
#include "hal_irq.hpp"
#include "hal_iwdg.hpp"
#include "initcall.h"

#define FLASH_KEY1       (0x45670123U)
#define FLASH_KEY2       (0xCDEF89ABU)
#define FLASH_OP_TIMEOUT (0x10000000U)
#define FLASH_HALF_MASK  (0xFFFFU)
#define FLASH_HALF_BITS  (16U)
/* FPEC 只认 Code Flash 真实地址（0x0800_0000 起）；0x0000_0000 是启动别名区，
   写入 FLASH->ADDR 会被静默忽略（RM 第 32 章，实测）。 */
#define FLASH_ALIAS_BASE (0x08000000U)

#define FLASH_BLANK_WORD     (0xE339E339U) /**< CH32V407 擦除后空白 word（非 0xFFFFFFFF，见 RM 第 32 章） */
#define FLASH_VERIFY_SAMPLES (3U)          /**< 每扇区回读抽样点数：首/中/末 */

namespace
{

static bool is_range_valid(std::uint32_t addr, std::uint32_t len)
{
    /* 下界检查省略：PL_FLASH_BASE=0（0x0000_0000 系主映射）时 addr < 0 恒为假。
       上界先判 addr，避免 PL_FLASH_END - addr 下溢回绕。 */
    if (addr > PL_FLASH_END)
    {
        return false;
    }
    if (len > (PL_FLASH_END - addr))
    {
        return false;
    }

    return true;
}

/* 快速页编程写缓冲就绪：EVT 要求每写一个 32 位字后等 WRBSY 自动清 0 */
static void wait_loop_feed(void); /* 前置声明：wait_wr_ready 在前 */

static err_t wait_wr_ready(void)
{
    std::uint32_t loops = FLASH_OP_TIMEOUT;

    while (((FLASH->STATR & FLASH_STATR_WRBSY) != 0U) && (loops > 0U))
    {
        wait_loop_feed();
        loops--;
    }
    return (loops == 0U) ? ERR_FLASH : ERR_OK;
}

static std::uint32_t s_page_buf[PL_FLASH_PAGE_SIZE / 4U];

static void wait_loop_feed(void)
{
    /* 忙等周期喂狗：擦写最坏超时约 4.3s，与 IWDG 5s 窗口临界；
       不喂狗会在慢擦写时被咬死 → 复位重装死循环（板上实证）。 */
    static std::uint32_t s_loops = 0U;

    if ((++s_loops & 0xFFFFU) == 0U)
    {
        hal::Iwdg::feed();
    }
}

static err_t wait_ready(void)
{
    std::uint32_t loops = FLASH_OP_TIMEOUT;

    while (((FLASH->STATR & FLASH_STATR_BSY) != 0U) && (loops > 0U))
    {
        wait_loop_feed();
        loops--;
    }
    if (loops == 0U)
    {
        return ERR_FLASH;
    }
    if ((FLASH->STATR & FLASH_STATR_WRPRTERR) != 0U)
    {
        return ERR_FLASH;
    }

    return ERR_OK;
}

/* 退出增强读模式：CH32V407 要求擦写前先清 EHMOD、置 RSENACT、等 EHMODS=0，
   否则擦除/编程操作会被静默忽略（RM 第 32 章，实测）。 */
static void flash_exit_enhanced_read(void)
{
    FLASH->CTLR &= ~FLASH_CTLR_EHMOD;
    FLASH->CTLR |= FLASH_CTLR_RSENACT;
    for (std::uint32_t i = 0U; i < 100000U; i++)
    {
        if ((FLASH->STATR & FLASH_STATR_EHMODS) == 0U)
        {
            break;
        }
    }
    FLASH->CTLR &= ~FLASH_CTLR_RSENACT;
}

/* 恢复增强读模式：擦写完成后重新置 EHMOD 并等 EHMODS=1 确认生效。
   增强读关断时 flash 访问效率下降；Boot 跳转 App 前若未恢复，
   App 首段取指在 180MHz 兜底态下与预取未建立的窗口叠加可能饿死
   （板上实证，见 hal::ClockTree::deinit 修复注释）。 */
static void flash_enter_enhanced_read(void)
{
    FLASH->CTLR |= FLASH_CTLR_EHMOD;
    for (std::uint32_t i = 0U; i < 100000U; i++)
    {
        if ((FLASH->STATR & FLASH_STATR_EHMODS) != 0U)
        {
            break;
        }
    }
}

/* 清 EOP/WRPRTERR（写 1 清零） */
static void flash_clear_flags(void)
{
    FLASH->STATR = FLASH_STATR_EOP | FLASH_STATR_WRPRTERR;
}

static void flash_unlock(void)
{
    /* 标准锁 + 快速模式锁（FLOCK）双重解锁：CH32V407 在 FAST_LOCK/SCKMOD
       快速读模式下，擦写前必须同时解除 MODEKEYR 的 FLOCK，否则 PER/PG
       被静默忽略（RM 第 32 章，实测）。 */
    FLASH->KEYR = FLASH_KEY1;
    FLASH->KEYR = FLASH_KEY2;
    FLASH->MODEKEYR = FLASH_KEY1;
    FLASH->MODEKEYR = FLASH_KEY2;
}

/* 擦除后回读抽样校验：首 word、中间 word、末 word 必须全为空白值（§2.1） */
static err_t verify_blank_samples(std::uint32_t addr)
{
    static const std::uint32_t s_offsets[FLASH_VERIFY_SAMPLES] = {
        0U,
        (PL_FLASH_SECTOR_SIZE / 2U),
        (PL_FLASH_SECTOR_SIZE - 4U),
    };
    std::uint32_t i = 0U;

    for (i = 0U; i < FLASH_VERIFY_SAMPLES; i++)
    {
        if (*(const volatile std::uint32_t *)(addr + s_offsets[i]) != FLASH_BLANK_WORD)
        {
            return ERR_VERIFY;
        }
    }

    return ERR_OK;
}

/** @brief 向已解锁、已退出增强读的 Flash 写入一页（256B）；调用方持有 IRQ 临界区。
 *  @param page_addr  页首地址（256B 对齐，调用方已校验）。
 *  @param src        数据来源字节指针（相对页首，偏移已由调用方计算）。
 *  @param chunk      有效字节数（≤ PL_FLASH_PAGE_SIZE），剩余位置补 0xFFFFFFFF。
 *  @return ERR_OK / ERR_FLASH（写入超时）/ ERR_VERIFY（回读不符）。
 */
static err_t write_page_fast(std::uint32_t page_addr, const std::uint8_t *src, std::uint32_t chunk)
{
    std::uint32_t i = 0U;
    err_t ret = ERR_OK;

    /* 组一整页：有效数据 + 0xFF 补尾 */
    for (i = 0U; i < (PL_FLASH_PAGE_SIZE / 4U); i++)
    {
        s_page_buf[i] = 0xFFFFFFFFU;
    }
    for (i = 0U; i < chunk; i++)
    {
        reinterpret_cast<std::uint8_t *>(s_page_buf)[i] = src[i];
    }

    FLASH->CTLR |= FLASH_CTLR_PAGE_PG;
    ret = wait_ready();
    if (ret == ERR_OK)
    {
        ret = wait_wr_ready();
    }
    if (ret == ERR_OK)
    {
        /* EVT FLASH_ProgramPage_Fast：逐字写真实 Flash 地址，每字后等 WRBSY=0 */
        for (i = 0U; i < (PL_FLASH_PAGE_SIZE / 4U); i++)
        {
            *(volatile std::uint32_t *)((page_addr | FLASH_ALIAS_BASE) + i * 4U) = s_page_buf[i];
            ret = wait_wr_ready();
            if (ret != ERR_OK)
            {
                break;
            }
        }
    }
    if (ret == ERR_OK)
    {
        FLASH->CTLR |= FLASH_CTLR_PG_STRT;
        ret = wait_ready();
    }
    FLASH->CTLR &= ~FLASH_CTLR_PAGE_PG;

    if (ret != ERR_OK)
    {
        return ret;
    }

    /* 回读校验 */
    for (i = 0U; i < chunk; i++)
    {
        if (*(const volatile std::uint8_t *)(page_addr + i) != src[i])
        {
            return ERR_VERIFY;
        }
    }

    return ERR_OK;
}

} // namespace

namespace hal
{

void Flash::init()
{
    FLASH->CTLR |= FLASH_CTLR_LOCK;
}

std::uint32_t Flash::sector_size()
{
    return PL_FLASH_SECTOR_SIZE;
}

std::uint32_t Flash::sector_base(std::uint32_t addr)
{
    return addr & ~(PL_FLASH_SECTOR_SIZE - 1U);
}

err_t Flash::read(std::uint32_t addr, void *buf, std::uint32_t len)
{
    const std::uint8_t *src = (const std::uint8_t *)addr;
    std::uint8_t *dst = (std::uint8_t *)buf;
    std::uint32_t i = 0U;

    if ((buf == NULL) && (len != 0U))
    {
        return ERR_PARAM;
    }
    if (!is_range_valid(addr, len))
    {
        return ERR_PARAM;
    }

    for (i = 0U; i < len; i++)
    {
        dst[i] = src[i];
    }

    return ERR_OK;
}

err_t Flash::erase_sector(std::uint32_t addr)
{
    err_t ret = ERR_OK;
    std::uint32_t irq_state = 0U;

    if (((addr % PL_FLASH_SECTOR_SIZE) != 0U) || (!is_range_valid(addr, PL_FLASH_SECTOR_SIZE)))
    {
        return ERR_PARAM;
    }

    irq_state = hal::Irq::save();
    flash_unlock();
    flash_exit_enhanced_read();
    flash_clear_flags();
    FLASH->CTLR |= FLASH_CTLR_PER;
    FLASH->ADDR = addr | FLASH_ALIAS_BASE;
    FLASH->CTLR |= FLASH_CTLR_STRT;
    ret = wait_ready();
    FLASH->CTLR &= ~FLASH_CTLR_PER;
    flash_enter_enhanced_read();
    FLASH->CTLR |= FLASH_CTLR_LOCK;
    hal::Irq::restore(irq_state);

    if (ret == ERR_OK)
    {
        ret = verify_blank_samples(addr);
    }

    return ret;
}

err_t Flash::erase(std::uint32_t addr, std::uint32_t len)
{
    err_t ret = ERR_OK;
    std::uint32_t offset = 0U;

    if (((addr % PL_FLASH_SECTOR_SIZE) != 0U) || ((len % PL_FLASH_SECTOR_SIZE) != 0U) || (!is_range_valid(addr, len)))
    {
        return ERR_PARAM;
    }

    for (offset = 0U; offset < len; offset += PL_FLASH_SECTOR_SIZE)
    {
        ret = Flash::erase_sector(addr + offset);
        if (ret != ERR_OK)
        {
            return ret;
        }
    }

    return ERR_OK;
}

err_t Flash::write(std::uint32_t addr, const void *buf, std::uint32_t len)
{
    const std::uint8_t *src = reinterpret_cast<const std::uint8_t *>(buf);
    err_t ret = ERR_OK;
    std::uint32_t irq_state = 0U;
    std::uint32_t offset = 0U;

    if (((addr % 4U) != 0U) || ((len % 4U) != 0U) || (buf == NULL) || (len == 0U))
    {
        return ERR_PARAM;
    }
    /* CH32V407 只支持 256B 页编程（PAGE_PG + PG_STRT）；页首对齐是硬约束。 */
    if ((addr % PL_FLASH_PAGE_SIZE) != 0U)
    {
        return ERR_PARAM;
    }
    if (!is_range_valid(addr, len))
    {
        return ERR_PARAM;
    }

    irq_state = hal::Irq::save();
    flash_unlock();
    flash_exit_enhanced_read();
    flash_clear_flags();

    for (offset = 0U; offset < len; offset += PL_FLASH_PAGE_SIZE)
    {
        const std::uint32_t chunk = ((len - offset) > PL_FLASH_PAGE_SIZE) ? PL_FLASH_PAGE_SIZE : (len - offset);

        ret = write_page_fast(addr + offset, src + offset, chunk);
        if (ret != ERR_OK)
        {
            break;
        }
    }

    flash_enter_enhanced_read();
    FLASH->CTLR |= FLASH_CTLR_LOCK;
    hal::Irq::restore(irq_state);

    return ret;
}

bool Flash::is_blank(std::uint32_t addr, std::uint32_t len)
{
    std::uint32_t offset = 0U;

    if (!is_range_valid(addr, len))
    {
        return false;
    }

    for (offset = 0U; offset < len; offset++)
    {
        /* CH32V407 空白字节：偶地址 0x39、奇地址 0xE3（word 0xE339E339） */
        const std::uint8_t blank = (((addr + offset) & 1U) == 0U) ? 0x39U : 0xE3U;
        if (*(const volatile std::uint8_t *)(addr + offset) != blank)
        {
            return false;
        }
    }

    return true;
}

} // namespace hal

/* 类静态成员不能直接进 initcall 宏（:: 无法拼接符号名）：用文件级垫片转发 */
static void hal_flash_initcall(void)
{
    hal::Flash::init();
}

hw_pl_initcall(hal_flash_initcall);
