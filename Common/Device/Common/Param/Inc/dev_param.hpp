/**
 * @file    dev_param.hpp
 * @brief   PARAM 双份记录读写（网络参数/业务端口等用户参数）
 *
 * 契约（改错静默致现场故障）：① 布局与 docs/②架构契约/③Flash分区与Bootloader.md §5.3 逐字节一致（boot_record.h）；
 * ② 写入 = 擦非活动副本扇区 → 写 68B → 回读校验 CRC；
 * ③ 两份均无效时 load() 按出厂默认重建（docs/②架构契约/④远程升级协议.md §11 D4）；
 * ④ 升级会话期间禁止写（docs/②架构契约/③Flash分区与Bootloader.md §7.6，调用方把关）。
 * 详见 docs/②架构契约/③Flash分区与Bootloader.md §5.3、docs/②架构契约/④远程升级协议.md §11
 */

#pragma once

#include "boot_record.h"
#include "flash_map.h"
#include "err_code.h"
#include "record_store.hpp"

namespace dev {

/** @brief PARAM 存储服务。 */
class Param : public RecordStore<Param, dev_param_t, PARAM_BASE,
                                   PARAM_BASE + PARAM_SLOT_B_OFFSET> {
public:
    static Param &instance();

    /** @brief 读取：A/B 选有效且 seq 最大者；双份无效 → 出厂默认（不写 Flash）。 */
    err_t load(dev_param_t &out) const;

    /** @brief 写入：基类 save（seq+1、CRC、擦非活动副本、回读校验）。 */
    err_t save(const dev_param_t &rec);

    /** @brief 记录校验（magic + CRC，覆盖 64B）。 */
    static bool valid(const dev_param_t &rec);

    /** @brief 两份副本是否至少一份有效（Boot 写默认判定）。 */
    bool any_valid() const;

    /* ---- RecordStore 注入原语 ---- */
    static std::uint32_t compute_crc(const dev_param_t &rec);
    static bool read_valid(std::uint32_t addr);
    static void read_raw(std::uint32_t addr, dev_param_t &out);
    static err_t erase(std::uint32_t addr);
    static err_t write_raw(std::uint32_t addr, const dev_param_t &rec);
    static bool is_active_b();

private:
    Param() = default;
};

} // namespace dev
