/**
 * @file    boot.h
 * @brief   Bootloader 启动控制器：决策树（docs/②架构契约/③Flash分区与Bootloader.md §6.2）、安装（§6.3）、
 *          跳转（§6.4）、Golden 回滚（§8）
 *
 * 契约（改错静默致现场故障）：① run() 永不返回（跳 App/Recovery 或死等 IWDG）；
 * ② 本模块不得引用 Recovery 与 Application；③ 安装/回滚期间逐扇区喂狗、
 * 只写 BOOTMETA 与 APP，不写 Staging/Golden/Recovery/自身；
 * ④ 版本策略无关：不比较版本号，只复验长度/CRC/layout_ver（D5，docs/②架构契约/③Flash分区与Bootloader.md §7.4）。
 * 详见 docs/②架构契约/③Flash分区与Bootloader.md §6、§8
 */

#pragma once

#include <cstdint>

#include "boot_record.h"

namespace boot
{

class Controller
{
  public:
    static Controller &instance();

    /** @brief 入口：时钟树/gpio/initcall 完成后调用；永不返回。 */
    void run();

  private:
    bool install(dev_bootmeta_t &meta);
    bool rollback(dev_bootmeta_t &meta);
    bool app_crc_ok(const dev_bootmeta_t &meta);
    bool golden_ok(const dev_bootmeta_t &meta);
    void jump_app(dev_bootmeta_t &meta);
    void enter_recovery();
    void mark_failed(dev_bootmeta_t &meta, std::uint16_t error);
};

} // namespace boot
