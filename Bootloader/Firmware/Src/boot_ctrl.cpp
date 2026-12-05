/**
 * @file    boot_ctrl.cpp
 * @brief   Bootloader 启动控制器实现；契约见 boot.h
 */

#include "boot.h"

#include <cstring>

#include "board_config.h"
#include "crc_utils.h"
#include "dev_bootmeta.hpp"
#include "dev_param.hpp"
#include "flash_map.h"
#include "hal_clock_tree.hpp"
#include "hal_flash.hpp"
#include "hal_iwdg.hpp"
#include "hal_log.hpp"
#include "hal_rtc.hpp"

extern "C" void boot_led_service(void); /* boot_main.cpp：STAT 2s 闪烁 */

namespace boot
{

namespace
{

/* 内部错误码（docs/②架构契约/④远程升级协议.md §9.2，只落 last_error） */
constexpr std::uint16_t k_err_app_crc = 0x0102U;
constexpr std::uint16_t k_err_stg_crc = 0x0103U;
constexpr std::uint16_t k_err_golden_crc = 0x0104U;
constexpr std::uint16_t k_err_jump = 0x0105U;
constexpr std::uint16_t k_err_rollback = 0x0109U;

constexpr std::uint32_t k_copy_buf_bytes = PL_FLASH_PAGE_SIZE;

/* 拷贝缓冲：安装/回滚逐页搬运用（静态 .bss，docs/②架构契约/③Flash分区与Bootloader.md §6.3 禁栈大数组） */
std::uint8_t s_copy_buf[k_copy_buf_bytes] __attribute__((aligned(4)));

/** @brief 逐扇区拷贝：erase app 扇区 → 按页读 src 写 app → 回读校验 → 喂狗。 */
bool copy_sector(std::uint32_t dst, std::uint32_t src, std::uint32_t bytes)
{
    if (hal::Flash::erase(dst, PL_FLASH_SECTOR_SIZE) != ERR_OK)
    {
        return false;
    }

    std::uint32_t done = 0U;
    while (done < bytes)
    {
        const std::uint32_t chunk = (bytes - done) > k_copy_buf_bytes ? k_copy_buf_bytes : (bytes - done);
        boot_led_service();
        if (hal::Flash::read(src + done, s_copy_buf, chunk) != ERR_OK)
        {
            return false;
        }
        if (hal::Flash::write(dst + done, s_copy_buf, chunk) != ERR_OK)
        {
            return false;
        }
        done += chunk;
        hal::Iwdg::feed();
    }
    return true;
}

} // namespace

Controller &Controller::instance()
{
    static Controller s_inst;

    return s_inst;
}

bool Controller::app_crc_ok(const dev_bootmeta_t &meta)
{
    if ((meta.app_size == 0U) || (meta.app_size > APP_SIZE) || ((meta.app_size & 3U) != 0U))
    {
        return false;
    }
    hal::Iwdg::feed();
    return crc32_words_be(reinterpret_cast<const std::uint32_t *>(APP_BASE), meta.app_size / 4U) == meta.app_crc32;
}

bool Controller::golden_ok(const dev_bootmeta_t &meta)
{
    if ((meta.flags & BOOT_FLAG_GOLDEN_VALID) == 0U)
    {
        return false;
    }
    if ((meta.golden_size == 0U) || (meta.golden_size > APP_SIZE) || ((meta.golden_size & 3U) != 0U))
    {
        return false;
    }
    hal::Iwdg::feed();
    return crc32_words_be(reinterpret_cast<const std::uint32_t *>(GOLDEN_BASE), meta.golden_size / 4U) ==
           meta.golden_crc32;
}

void Controller::mark_failed(dev_bootmeta_t &meta, std::uint16_t error)
{
    meta.update_sta = BOOT_STATE_FAILED;
    meta.last_error = error;
    (void)dev::BootMeta::instance().write(meta);
}

void Controller::run()
{
    dev_bootmeta_t meta = {};
    hal::ResetCause cause = hal::ClockTree::instance().reset_cause();

    /* A. RTC DR0 强制恢复（优先级最高，docs/②架构契约/③Flash分区与Bootloader.md §6.2） */
    std::uint32_t dr0 = 0U;
    if ((hal::Rtc::read(0U, dr0) == ERR_OK) && (dr0 == hal::Rtc::kDead))
    {
        (void)hal::Rtc::write(0U, 0U);
        (void)dev::BootMeta::instance().read(meta);
        if (meta.update_sta != BOOT_STATE_RECOVERY_REQ)
        {
            meta.update_sta = BOOT_STATE_RECOVERY_REQ;
            (void)dev::BootMeta::instance().write(meta);
        }
        hal::Log::write(hal::Log::Level::Info, "boot", "bkp force recovery");
        enter_recovery();
    }

    for (;;)
    {
        boot_led_service();
        if (!dev::BootMeta::instance().any_valid())
        {
            /* C. 两份记录均无效：写默认记录 → 进 Recovery（docs/②架构契约/③Flash分区与Bootloader.md §6.2） */
            (void)dev::BootMeta::instance().read(meta); /* 默认记录 */
            (void)dev::BootMeta::instance().write(meta);
            hal::Log::write(hal::Log::Level::Warn, "boot", "no valid bootmeta, default");
            enter_recovery();
        }

        /* PARAM 双份均无效：Bootloader 写默认（docs/②架构契约/③Flash分区与Bootloader.md §3 擦写方） */
        if (!dev::Param::instance().any_valid())
        {
            dev_param_t p = {};
            (void)dev::Param::instance().load(p); /* 出厂默认 */
            (void)dev::Param::instance().save(p);
            hal::Log::write(hal::Log::Level::Warn, "boot", "no valid param, defaults");
        }

        (void)dev::BootMeta::instance().read(meta);

        /* B. 未确认启动计数（docs/②架构契约/③Flash分区与Bootloader.md §6.2、§9）。
           例外：STAGED/INSTALLING 为待安装镜像，安装/重装优先于旧 App 的回滚判定
           （BootMeta 的 UNCONFIRMED/fail_count 属于旧 App，0x04 新会话已清零）。 */
        const bool pending_install =
            (meta.update_sta == BOOT_STATE_STAGED) || (meta.update_sta == BOOT_STATE_INSTALLING);
        if (!pending_install && ((meta.flags & BOOT_FLAG_APP_UNCONFIRMED) != 0U))
        {
            if (cause.pin)
            {
                (void)hal::Rtc::write(1U, 0U); /* 人工 NRST：不计入，留给下次判定 */
            }
            else
            {
                if (meta.fail_count < 0xFFFFU)
                {
                    meta.fail_count++;
                }
                (void)dev::BootMeta::instance().write(meta);
                hal::Log::write(hal::Log::Level::Warn, "boot", "unconfirmed boot %u/3", (unsigned)meta.fail_count);

                if (meta.fail_count >= 3U)
                {
                    if (golden_ok(meta) && (meta.app_crc32 == meta.golden_crc32))
                    {
                        mark_failed(meta, k_err_rollback); /* Golden 也起不来：不再重复回滚 */
                        enter_recovery();
                    }
                    if (golden_ok(meta))
                    {
                        if (rollback(meta))
                        {
                            jump_app(meta);
                        }
                        continue; /* rollback 失败已写 FAILED → 重新决策 */
                    }
                    mark_failed(meta, k_err_rollback);
                    enter_recovery();
                }
            }
            /* fail_count < 3 或人工复位：落入 D 分支继续判定 */
        }

        /* D. 记录有效分支（docs/②架构契约/③Flash分区与Bootloader.md §6.2） */
        if (meta.layout_ver != 1U)
        {
            hal::Log::write(hal::Log::Level::Err, "boot", "layout_ver %u unsupported", (unsigned)meta.layout_ver);
            enter_recovery();
        }
        if ((meta.flags & BOOT_FLAG_FORCE_RECOVERY) != 0U)
        {
            meta.flags &= ~BOOT_FLAG_FORCE_RECOVERY;
            (void)dev::BootMeta::instance().write(meta);
            enter_recovery();
        }

        switch (meta.update_sta)
        {
        case BOOT_STATE_RECOVERY_REQ:
        case BOOT_STATE_DOWNLOADING:
            enter_recovery();
            break;
        case BOOT_STATE_STAGED:
        case BOOT_STATE_INSTALLING:
            if (install(meta))
            {
                jump_app(meta);
            }
            continue; /* 失败已写 FAILED → 重新决策 */
        case BOOT_STATE_ROLLBACK:
            if (rollback(meta))
            {
                jump_app(meta);
            }
            continue;
        case BOOT_STATE_FAILED:
        case BOOT_STATE_IDLE:
        default:
            if (app_crc_ok(meta))
            {
                jump_app(meta);
            }
            if (golden_ok(meta))
            {
                if (rollback(meta))
                {
                    jump_app(meta);
                }
                continue;
            }
            mark_failed(meta, k_err_app_crc);
            enter_recovery();
            break;
        }
    }
}

bool Controller::install(dev_bootmeta_t &meta)
{
    /* 前置条件（docs/②架构契约/③Flash分区与Bootloader.md §6.3）：长度、Staging CRC、版本格式、layout_ver */
    if ((meta.stg_size == 0U) || (meta.stg_size > APP_SIZE) || ((meta.stg_size & 3U) != 0U))
    {
        hal::Log::write(hal::Log::Level::Err, "boot", "install: bad stg_size %lu", (unsigned long)meta.stg_size);
        mark_failed(meta, k_err_stg_crc);
        return false;
    }

    hal::Iwdg::feed();
    const std::uint32_t stg_crc =
        crc32_words_be(reinterpret_cast<const std::uint32_t *>(STAGING_BASE), meta.stg_size / 4U);
    if (stg_crc != meta.stg_crc32)
    {
        hal::Log::write(hal::Log::Level::Err, "boot", "install: stg crc %08lx != %08lx", (unsigned long)stg_crc,
                        (unsigned long)meta.stg_crc32);
        mark_failed(meta, k_err_stg_crc);
        return false;
    }

    /* 状态迁移先行（docs/②架构契约/③Flash分区与Bootloader.md §5.4）：先写 INSTALLING，再动 App */
    meta.update_sta = BOOT_STATE_INSTALLING;
    if (dev::BootMeta::instance().write(meta) != ERR_OK)
    {
        return false;
    }

    /* 逐 4KB 扇区：擦 App 扇区 → 从 Staging 拷页 → 喂狗（docs/②架构契约/③Flash分区与Bootloader.md §6.3） */
    const std::uint32_t full = meta.stg_size & ~(PL_FLASH_SECTOR_SIZE - 1U);
    std::uint32_t off = 0U;
    for (; off < full; off += PL_FLASH_SECTOR_SIZE)
    {
        if (!copy_sector(APP_BASE + off, STAGING_BASE + off, PL_FLASH_SECTOR_SIZE))
        {
            hal::Log::write(hal::Log::Level::Err, "boot", "install copy failed @%08lx", (unsigned long)off);
            mark_failed(meta, 0x0009U); /* E_FLASH */
            return false;
        }
    }
    if (off < meta.stg_size)
    {
        if (!copy_sector(APP_BASE + off, STAGING_BASE + off, meta.stg_size - off))
        {
            mark_failed(meta, 0x0009U);
            return false;
        }
    }

    /* 整片 CRC 复算 + 提交（docs/②架构契约/③Flash分区与Bootloader.md §6.3 步 4/5） */
    hal::Iwdg::feed();
    const std::uint32_t app_crc = crc32_words_be(reinterpret_cast<const std::uint32_t *>(APP_BASE), meta.stg_size / 4U);
    if (app_crc != meta.stg_crc32)
    {
        hal::Log::write(hal::Log::Level::Err, "boot", "install verify crc %08lx", (unsigned long)app_crc);
        mark_failed(meta, k_err_app_crc);
        return false;
    }

    meta.app_size = meta.stg_size;
    meta.app_crc32 = meta.stg_crc32;
    std::memcpy(meta.app_version, meta.stg_version, sizeof(meta.app_version));
    meta.update_sta = BOOT_STATE_IDLE;
    meta.fail_count = 0U;
    meta.flags &= ~BOOT_FLAG_ROLLED_BACK;
    meta.flags |= BOOT_FLAG_APP_UNCONFIRMED;
    meta.last_error = 0U;
    if (dev::BootMeta::instance().write(meta) != ERR_OK)
    {
        return false;
    }

    hal::Log::write(hal::Log::Level::Info, "boot", "install done, app %lu bytes crc %08lx",
                    (unsigned long)meta.app_size, (unsigned long)meta.app_crc32);
    return true;
}

bool Controller::rollback(dev_bootmeta_t &meta)
{
    /* Golden 校验（docs/②架构契约/③Flash分区与Bootloader.md §8 步 1）；失败不回滚 */
    if (!golden_ok(meta))
    {
        hal::Log::write(hal::Log::Level::Err, "boot", "rollback: golden invalid");
        mark_failed(meta, k_err_golden_crc);
        return false;
    }

    meta.update_sta = BOOT_STATE_ROLLBACK;
    if (meta.rollback_cnt < 0xFFFFU)
    {
        meta.rollback_cnt++;
    }
    if (dev::BootMeta::instance().write(meta) != ERR_OK)
    {
        return false;
    }

    const std::uint32_t full = meta.golden_size & ~(PL_FLASH_SECTOR_SIZE - 1U);
    std::uint32_t off = 0U;
    for (; off < full; off += PL_FLASH_SECTOR_SIZE)
    {
        if (!copy_sector(APP_BASE + off, GOLDEN_BASE + off, PL_FLASH_SECTOR_SIZE))
        {
            mark_failed(meta, 0x0009U);
            return false;
        }
    }
    if (off < meta.golden_size)
    {
        if (!copy_sector(APP_BASE + off, GOLDEN_BASE + off, meta.golden_size - off))
        {
            mark_failed(meta, 0x0009U);
            return false;
        }
    }

    hal::Iwdg::feed();
    const std::uint32_t app_crc =
        crc32_words_be(reinterpret_cast<const std::uint32_t *>(APP_BASE), meta.golden_size / 4U);
    if (app_crc != meta.golden_crc32)
    {
        mark_failed(meta, k_err_app_crc);
        return false;
    }

    meta.app_size = meta.golden_size;
    meta.app_crc32 = meta.golden_crc32;
    std::memset(meta.app_version, 0, sizeof(meta.app_version));
    meta.update_sta = BOOT_STATE_IDLE;
    meta.fail_count = 0U;
    meta.flags |= BOOT_FLAG_ROLLED_BACK;
    meta.flags |= BOOT_FLAG_APP_UNCONFIRMED;
    meta.last_error = k_err_rollback;
    if (dev::BootMeta::instance().write(meta) != ERR_OK)
    {
        return false;
    }

    hal::Log::write(hal::Log::Level::Info, "boot", "rollback done #%u", (unsigned)meta.rollback_cnt);
    return true;
}

void Controller::jump_app(dev_bootmeta_t &meta)
{
    /* 跳转前置检查（docs/②架构契约/③Flash分区与Bootloader.md §6.4） */
    if (!app_crc_ok(meta))
    {
        mark_failed(meta, k_err_app_crc);
        return; /* 重新决策（FAILED 分支） */
    }
    const std::uint32_t entry = *(const volatile std::uint32_t *)APP_BASE;
    if ((entry & 0x7FU) != 0x6FU)
    {
        mark_failed(meta, k_err_jump);
        return;
    }

    /* 未确认标志 + DR1 日志镜像（docs/②架构契约/③Flash分区与Bootloader.md §6.2/§6.4） */
    if ((meta.flags & BOOT_FLAG_APP_UNCONFIRMED) == 0U)
    {
        dev_bootmeta_t m = meta;
        m.flags |= BOOT_FLAG_APP_UNCONFIRMED;
        (void)dev::BootMeta::instance().write(m);
    }
    (void)hal::Rtc::write(1U, hal::Rtc::kCode);

    hal::Log::write(hal::Log::Level::Info, "boot", "jump app @0x%lx", (unsigned long)APP_BASE);
    hal::Iwdg::feed();
    hal::ClockTree::instance().jump(APP_BASE);
    for (;;)
    {
    }
}

void Controller::enter_recovery()
{
    hal::Log::write(hal::Log::Level::Info, "boot", "enter recovery @0x%lx", (unsigned long)RECOVERY_BASE);
    hal::Iwdg::feed();
    hal::ClockTree::instance().jump(RECOVERY_BASE);
    for (;;)
    {
    }
}

} // namespace boot
