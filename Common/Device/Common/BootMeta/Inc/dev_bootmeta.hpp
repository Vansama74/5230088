/**
 * @file    dev_bootmeta.hpp
 * @brief   BOOTMETA 双份记录读写（升级状态机唯一落盘处）
 *
 * 契约（改错静默致现场故障）：① 布局与 docs/②架构契约/③Flash分区与Bootloader.md §5.2 逐字节一致（boot_record.h）；
 * ② 写入 = 擦非活动副本扇区 → 写 160B → 回读校验 CRC，禁止擦活动副本；
 * ③ 擦写期间关全局中断并喂 IWDG（调用方负责喂狗）；
 * ④ 两份均无效时 read() 返回默认记录（不写 Flash，写回时机由调用方决定）。
 * 详见 docs/②架构契约/③Flash分区与Bootloader.md §5、§6
 */

#pragma once

#include "boot_record.h"
#include "flash_map.h"
#include "err_code.h"
#include "record_store.hpp"

namespace dev {

/** @brief BOOTMETA 存储服务（静态实例；RecordStore CRTP 骨架，M11 #24）。 */
class BootMeta : public RecordStore<BootMeta, dev_bootmeta_t, BOOTMETA_BASE,
                                    BOOTMETA_BASE + BOOTMETA_SLOT_B_OFFSET> {
public:
    static BootMeta &instance();

    /** @brief 读取：A/B 选有效且 seq 最大者；双份无效 → 填默认记录（基类 load 包装）。 */
    err_t read(dev_bootmeta_t &out) const;

    /** @brief 写入：基类 save（seq+1、CRC、擦非活动副本、回读校验）。 */
    err_t write(const dev_bootmeta_t &rec);

    /** @brief 记录校验（magic/rec_ver/rec_size/CRC）。 */
    static bool valid(const dev_bootmeta_t &rec);

    /** @brief 两份副本是否至少一份有效（基类 any_valid 转发）。 */
    bool any_valid() const;

    /* ---- RecordStore 注入原语（chip access：hal::Flash 三平台事实不变） ---- */
    static std::uint32_t compute_crc(const dev_bootmeta_t &rec);
    static bool read_valid(std::uint32_t addr);
    static void read_raw(std::uint32_t addr, dev_bootmeta_t &out);
    static err_t erase(std::uint32_t addr);
    static err_t write_raw(std::uint32_t addr, const dev_bootmeta_t &rec);
    static bool is_active_b();

private:
    BootMeta() = default;
};

} // namespace dev
