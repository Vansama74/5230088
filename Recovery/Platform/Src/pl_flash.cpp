/**
 * @file    pl_flash.cpp
 * @brief   内部 Flash 4KB 扇区擦除、逐字编程与回读校验；契约见 pl_flash.h
 *
 * 详见 docs/02_HAL_BSP接口设计.md §2.1
 */

#include "pl_flash.h"

#include <stddef.h>

#include "ch32v4x7.h"
#include "initcall.h"
#include "pl_irq.h"

#define FLASH_KEY1          (0x45670123U)
#define FLASH_KEY2          (0xCDEF89ABU)
#define FLASH_OP_TIMEOUT    (0x10000000U)
#define FLASH_HALF_MASK     (0xFFFFU)
#define FLASH_HALF_BITS     (16U)
#define FLASH_BLANK_WORD    (0xFFFFFFFFU)   /**< 擦除后空白 word 的期望值 */
#define FLASH_VERIFY_SAMPLES (3U)           /**< 每扇区回读抽样点数：首/中/末 */

static bool is_range_valid(uint32_t addr, uint32_t len)
{
    /* 下界检查省略：PL_FLASH_BASE=0（0x0000_0000 系主映射）时 addr < 0 恒为假。
       上界先判 addr，避免 PL_FLASH_END - addr 下溢回绕。 */
    if (addr > PL_FLASH_END) {
        return false;
    }
    if (len > (PL_FLASH_END - addr)) {
        return false;
    }

    return true;
}

static err_t wait_ready(void)
{
    uint32_t loops = FLASH_OP_TIMEOUT;

    while (((FLASH->STATR & FLASH_STATR_BSY) != 0U) && (loops > 0U)) {
        loops--;
    }
    if (loops == 0U) {
        return ERR_FLASH;
    }
    if ((FLASH->STATR & FLASH_STATR_WRPRTERR) != 0U) {
        return ERR_FLASH;
    }

    return ERR_OK;
}

static void flash_unlock(void)
{
    FLASH->KEYR = FLASH_KEY1;
    FLASH->KEYR = FLASH_KEY2;
}

/* 擦除后回读抽样校验：首 word、中间 word、末 word 必须全为 0xFF（docs/02 §2.1） */
static err_t verify_blank_samples(uint32_t addr)
{
    static const uint32_t s_offsets[FLASH_VERIFY_SAMPLES] = {
        0U, (PL_FLASH_SECTOR_SIZE / 2U), (PL_FLASH_SECTOR_SIZE - 4U),
    };
    uint32_t i = 0U;

    for (i = 0U; i < FLASH_VERIFY_SAMPLES; i++) {
        if (*(const volatile uint32_t *)(addr + s_offsets[i]) != FLASH_BLANK_WORD) {
            return ERR_VERIFY;
        }
    }

    return ERR_OK;
}

void pl_flash_init(void)
{
    FLASH->CTLR |= FLASH_CTLR_LOCK;
}

uint32_t pl_flash_sector_size(void)
{
    return PL_FLASH_SECTOR_SIZE;
}

uint32_t pl_flash_sector_base(uint32_t addr)
{
    return addr & ~(PL_FLASH_SECTOR_SIZE - 1U);
}

err_t pl_flash_read(uint32_t addr, void *buf, uint32_t len)
{
    const uint8_t *src = (const uint8_t *)addr;
    uint8_t *dst = (uint8_t *)buf;
    uint32_t i = 0U;

    if ((buf == NULL) && (len != 0U)) {
        return ERR_PARAM;
    }
    if (!is_range_valid(addr, len)) {
        return ERR_PARAM;
    }

    for (i = 0U; i < len; i++) {
        dst[i] = src[i];
    }

    return ERR_OK;
}

err_t pl_flash_erase_sector(uint32_t addr)
{
    err_t ret = ERR_OK;
    uint32_t irq_state = 0U;

    if (((addr % PL_FLASH_SECTOR_SIZE) != 0U) || (!is_range_valid(addr, PL_FLASH_SECTOR_SIZE))) {
        return ERR_PARAM;
    }

    irq_state = pl_irq_save();
    flash_unlock();
    FLASH->CTLR |= FLASH_CTLR_PER;
    FLASH->ADDR = addr;
    FLASH->CTLR |= FLASH_CTLR_STRT;
    ret = wait_ready();
    FLASH->CTLR &= ~FLASH_CTLR_PER;
    FLASH->CTLR |= FLASH_CTLR_LOCK;
    pl_irq_restore(irq_state);

    if (ret == ERR_OK) {
        ret = verify_blank_samples(addr);
    }

    return ret;
}

err_t pl_flash_erase(uint32_t addr, uint32_t len)
{
    err_t ret = ERR_OK;
    uint32_t offset = 0U;

    if (((addr % PL_FLASH_SECTOR_SIZE) != 0U) || ((len % PL_FLASH_SECTOR_SIZE) != 0U) ||
        (!is_range_valid(addr, len))) {
        return ERR_PARAM;
    }

    for (offset = 0U; offset < len; offset += PL_FLASH_SECTOR_SIZE) {
        ret = pl_flash_erase_sector(addr + offset);
        if (ret != ERR_OK) {
            return ret;
        }
    }

    return ERR_OK;
}

err_t pl_flash_write(uint32_t addr, const void *buf, uint32_t len)
{
    const uint8_t *src = (const uint8_t *)buf;
    err_t ret = ERR_OK;
    uint32_t irq_state = 0U;
    uint32_t offset = 0U;
    uint32_t word = 0U;
    uint32_t verify = 0U;

    if (((addr % 4U) != 0U) || ((len % 4U) != 0U) || (buf == NULL) || (len == 0U)) {
        return ERR_PARAM;
    }
    if (!is_range_valid(addr, len)) {
        return ERR_PARAM;
    }

    irq_state = pl_irq_save();
    flash_unlock();

    for (offset = 0U; offset < len; offset += 4U) {
        word = (uint32_t)src[offset] | ((uint32_t)src[offset + 1U] << 8) |
               ((uint32_t)src[offset + 2U] << 16) | ((uint32_t)src[offset + 3U] << 24);

        FLASH->CTLR |= FLASH_CTLR_PG;
        *(volatile uint16_t *)(addr + offset) = (uint16_t)(word & FLASH_HALF_MASK);
        ret = wait_ready();
        if (ret == ERR_OK) {
            *(volatile uint16_t *)(addr + offset + 2U) = (uint16_t)(word >> FLASH_HALF_BITS);
            ret = wait_ready();
        }
        FLASH->CTLR &= ~FLASH_CTLR_PG;

        if (ret != ERR_OK) {
            break;
        }

        verify = *(volatile uint32_t *)(addr + offset);
        if (verify != word) {
            ret = ERR_VERIFY;
            break;
        }
    }

    FLASH->CTLR |= FLASH_CTLR_LOCK;
    pl_irq_restore(irq_state);

    return ret;
}

bool pl_flash_is_blank(uint32_t addr, uint32_t len)
{
    uint32_t offset = 0U;

    if (!is_range_valid(addr, len)) {
        return false;
    }

    for (offset = 0U; offset < len; offset++) {
        if (*(const volatile uint8_t *)(addr + offset) != 0xFFU) {
            return false;
        }
    }

    return true;
}

hw_pl_initcall(pl_flash_init);
