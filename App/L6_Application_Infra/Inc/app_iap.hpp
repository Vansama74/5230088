/**
 * @file    app_iap.hpp
 * @brief   App 0E 升级服务：Common svc::Iap::UdpIap（Role=App）+ UDP 10011 + 启动确认
 *
 * 契约（改错静默致现场故障）：① 全部入口只在 NetAO RTC 调用（lwIP 铁律）；
 * ② App 角色差异（0x04 回 E_STATE、0x05 回哨兵、0x06 写 DR0+RECOVERY_REQ
 * 后 50ms 复位）在 Common 会话内实现；③ app_ota_confirm 只允许启动自检后
 * 调用一次（清 APP_UNCONFIRMED/fail_count、回写版本、清 DR1）。
 * 详见 docs/②架构契约/④远程升级协议.md §4
 */

#pragma once

#include <cstdint>

namespace app 
{

class IapService
{
  public:
    static IapService &instance();

    /** @brief NetAO initial 内调用：会话 init + UDP 10011 监听。 */
    void init();

    /** @brief NetAO 每轮调用（tick_services 尾）：会话超时/延迟复位。 */
    void poll();

  private:
    IapService() = default;
};

/** @brief 启动自检后（约 3s）确认新镜像：清未确认标志并回写版本。 */
void app_ota_confirm();

} // namespace app
