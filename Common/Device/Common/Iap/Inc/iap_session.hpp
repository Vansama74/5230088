/**
 * @file    iap_session.hpp
 * @brief   IAP 会话与命令层（docs/②架构契约/②接口契约.md（附录卷 II） §5.3、docs/②架构契约/④远程升级协议.md §4）：通道 owner、bitmap、
 *          缺帧列表、0x01~0x07 处理器表、会话超时与延迟复位
 *
 * 契约（改错静默致现场故障）：① 会话骨架协议无关，命令语义在处理器表内
 * （可替换点 ②），0E 魔数/CRC 只存在于 Parser；② App/Recovery 共享本组件，
 * 角色差异经 Role（App：0x04→E_STATE、0x05→哨兵；0x06 写 DR0+RECOVERY_REQ）；
 * ③ 会话状态落 dev::BootMeta；bitmap/缺帧列表为 RAM 会话态（复位丢失）；
 * ④ 擦/写 Flash 期间关全局中断（pl_flash 内部），帧可丢、由缺帧列表恢复；
 * ⑤ 0x02 在下载会话中丢弃、不应答（docs/②架构契约/③Flash分区与Bootloader.md §7.6）；0x06/0x07 应答后 50ms
 * 复位由 poll() 执行。
 */

#pragma once

#include <cstdint>

#include "err_code.h"
#include "iap_frame.hpp"
#include "iap_parser.hpp"

namespace iap {

/** @brief 传输注入：send 回送当前帧到请求源（广播/单播路由由实现负责）。 */
struct Transport {
    virtual ~Transport() = default;
    virtual err_t send(const std::uint8_t *buf, std::uint32_t len) = 0;
    virtual std::uint32_t now_ms() = 0;
};

/** @brief 运行角色：App 与 Recovery 的行为差异（docs/②架构契约/④远程升级协议.md §4.5/§4.6/§4.7）。 */
enum class Role : std::uint8_t { App, Recovery };

class Session {
public:
    void init(Role role, Transport *transport);

    /** @brief 0x02 落盘后回调（角色层接 svc::Net::set_ip 运行时生效）。 */
    void set_apply_ip(void (*cb)(const std::uint8_t ip[4], const std::uint8_t mask[4],
                                 const std::uint8_t gw[4]))
    {
        apply_ip_ = cb;
    }

    /** @brief 收包入口：解析（CRC 探测）+ 命令分派；非法帧丢弃不应答。 */
    void on_datagram(const std::uint8_t *buf, std::uint32_t nbytes);

    /** @brief 周期调用：会话超时、0x05 完成/补发轮次、0x06/0x07 延迟复位。 */
    void poll();

    /** @brief 下载会话是否进行中（角色层 60s 等待/超时逻辑用）。 */
    bool downloading() const
    {
        return owner_active_;
    }

    /** @brief 已收到的有效 0x05 数据帧累计数（RUN 灯数据同步闪烁用）。 */
    std::uint32_t rx_frames() const
    {
        return rx_frames_;
    }

    /** @brief 公开命令处理入口（iap::Command 转发面，裁决 #27）：
     *  按处理器表执行当前请求帧对应命令；无处理器返回 ERR_UNSUPPORTED。 */
    err_t exec_cmd(std::uint8_t cmd);

private:
    using HandlerFn = void (Session::*)(const Frame &req);

    void h_report_ip(const Frame &req);      /* 0x01 */
    void h_set_ip(const Frame &req);         /* 0x02 */
    void h_report_status(const Frame &req);  /* 0x03 */
    void h_prepare(const Frame &req);        /* 0x04 */
    void h_transfer(const Frame &req);       /* 0x05 */
    void h_enter_recovery(const Frame &req); /* 0x06 */
    void h_reboot(const Frame &req);         /* 0x07 */

    void reply(std::uint32_t ack_cmd, const std::uint32_t *data, std::uint16_t len);
    void abort_session(std::uint32_t last_error);
    void eval_completion();

    static const HandlerFn s_handlers[8];

    Role role_{Role::Recovery};
    Transport *transport_{nullptr};
    void (*apply_ip_)(const std::uint8_t ip[4], const std::uint8_t mask[4],
                      const std::uint8_t gw[4]) = nullptr;

    /* 会话态（RAM） */
    bool owner_active_{false};
    bool completion_armed_{false};
    bool reset_pending_{false};
    std::uint32_t session_start_ms_{0U};
    std::uint32_t last_activity_ms_{0U};
    std::uint32_t last_frame_ms_{0U};
    std::uint32_t reset_due_ms_{0U};
    std::uint16_t resend_rounds_{0U};
    std::uint16_t max_frames_{0U};

    std::uint32_t stg_size_{0U};
    std::uint32_t stg_crc_decl_{0U};
    bool has_declared_crc_{false};
    std::uint8_t stg_version_[32]{};

    std::uint8_t bitmap_[IAP_FRAME_MAX_PAYLOAD / 8U]{}; /* 256 bit */
    std::uint32_t rx_frames_{0U};                       /* 有效 0x05 帧累计（LED 同步） */

    /* 帧工作区（docs/②架构契约/④远程升级协议.md §6.3：1KB 级缓冲禁上栈；Session 为静态实例） */
    Frame m_req_{};
    Frame m_reply_{};
};

} // namespace iap
