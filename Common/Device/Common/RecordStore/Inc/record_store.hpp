/**
 * @file    record_store.hpp
 * @brief   双份记录存取骨架（RecordStore CRTP，docs/②架构契约/①架构与总规划.md §4.14.4）
 *
 * 裁决 #24：BootMeta/Param 的「双份 + CRC + 选主 + 轮换」归一为 CRTP 骨架。
 * Derived 注入四个静态原语（compute_crc/read_valid/read_raw/erase/write_raw/
 * is_active_b）——即 BootMeta/Param 各自保留与 hal::Flash 的边界（三平台事实
 * 不变，docs/②架构契约/①架构与总规划.md §7 #8）。
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace dev {

/** @brief 双份记录存取：T=记录类型（packed struct），地址参数化。 */
template <typename Derived, typename T, std::uint32_t SlotA, std::uint32_t SlotB>
class RecordStore {
public:
    /** @brief 读取：A/B 选有效且 seq 最大者；双份无效返回 ERR_IO（不写 Flash）。 */
    err_t load(T &out) const
    {
        const bool a_ok = Derived::read_valid(SlotA);
        const bool b_ok = Derived::read_valid(SlotB);

        if (!a_ok && !b_ok) {
            return ERR_IO;
        }

        T a = {};
        T b = {};
        if (a_ok) {
            Derived::read_raw(SlotA, a);
        }
        if (b_ok) {
            Derived::read_raw(SlotB, b);
        }

        const bool take_b = b_ok && (!a_ok || (static_cast<std::int32_t>(b.seq - a.seq) > 0));
        out = take_b ? b : a;

        return ERR_OK;
    }

    /** @brief 写入：seq+1、CRC、擦非活动副本、回读校验。 */
    err_t save(const T &rec)
    {
        T w = rec;

        w.seq = rec.seq + 1U;
        w.crc32 = Derived::compute_crc(w);

        const bool active_is_b = Derived::is_active_b();
        const std::uint32_t dst = active_is_b ? SlotA : SlotB;

        if (Derived::erase(dst) != ERR_OK) {
            return ERR_FLASH;
        }
        if (Derived::write_raw(dst, w) != ERR_OK) {
            return ERR_FLASH;
        }

        T v = {};
        Derived::read_raw(dst, v);
        if (v.crc32 != w.crc32) {
            return ERR_VERIFY;
        }

        return ERR_OK;
    }

    /** @brief 两份副本是否至少一份有效。 */
    bool any_valid() const
    {
        return Derived::read_valid(SlotA) || Derived::read_valid(SlotB);
    }

protected:
    RecordStore() = default;
};

} // namespace dev
