/**
 * @file    app_iap.cpp
 * @brief   App 0E 升级服务实现；契约见 app_iap.hpp
 *
 * 传输与会话在 Common（svc::Iap::UdpIap，传输层去重）：本层只注入角色
 * （Role=App）与启动确认。
 */

#include "app_iap.hpp"

#include <cstring>

#include "boot_record.h"
#include "dev_bootmeta.hpp"
#include "fw_version.h"
#include "hal_log.hpp"
#include "hal_rtc.hpp"
#include "svc_iap_udp.hpp"

namespace app
{

IapService &IapService::instance()
{
    static IapService s_inst;

    return s_inst;
}

void IapService::init()
{
    svc::Iap::UdpIap::init(svc::Iap::Role::App);
}

void IapService::poll()
{
    svc::Iap::UdpIap::poll();
}

void app_ota_confirm()
{
    dev_bootmeta_t m = {};
    (void)dev::BootMeta::instance().read(m);

    const bool need_write = ((m.flags & BOOT_FLAG_APP_UNCONFIRMED) != 0U) || (m.fail_count != 0U) ||
                            (m.update_sta == BOOT_STATE_FAILED) ||
                            (std::memcmp(m.app_version, FW_VERSION, sizeof(FW_VERSION) - 1U) != 0);

    if (need_write)
    {
        m.flags &= ~BOOT_FLAG_APP_UNCONFIRMED;
        m.fail_count = 0U;
        /* App 已存活并自检通过：FAILED → IDLE（docs/②架构契约/③Flash分区与Bootloader.md 状态机允许，0x03 恢复状态 0）。
           否则 0x03 永远上报状态 2（板上实证：Boot 在 App 崩后写 FAILED，
           随后 FAILED 分支又跳回完好的 App，meta 停在 FAILED）。 */
        if (m.update_sta == BOOT_STATE_FAILED)
        {
            m.update_sta = BOOT_STATE_IDLE;
        }
        /* 版本回写：安装时未声明版本（0x04 无 version）时由 App 首启写回（docs/②架构契约/③Flash分区与Bootloader.md §10.5） */
        std::memset(m.app_version, 0, sizeof(m.app_version));
        std::memcpy(m.app_version, FW_VERSION, sizeof(FW_VERSION) - 1U);
        (void)dev::BootMeta::instance().write(m);
        hal::Log::write(hal::Log::Level::Info, "ota", "confirm %s", FW_VERSION);
    }
    (void)hal::Rtc::write(1U, 0U); /* 清 DR1 日志镜像 */
}

} // namespace app
