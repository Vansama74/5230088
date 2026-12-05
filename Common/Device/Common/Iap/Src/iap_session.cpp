/**
 * @file    iap_session.cpp
 * @brief   IAP 会话与 0E 命令层实现；契约见 iap_session.hpp、docs/②架构契约/④远程升级协议.md §4
 */

#include "iap_session.hpp"

#include <cstring>

#include "crc_utils.h"
#include "dev_bootmeta.hpp"
#include "dev_param.hpp"
#include "flash_map.h"
#include "hal_clock_tree.hpp"
#include "hal_flash.hpp"
#include "hal_iwdg.hpp"
#include "hal_log.hpp"
#include "hal_rtc.hpp"

namespace iap
{

namespace
{

constexpr std::uint32_t k_idle_timeout_ms = 60000U;   /* docs/②架构契约/④远程升级协议.md §2.3 */
constexpr std::uint32_t k_total_timeout_ms = 600000U; /* docs/②架构契约/④远程升级协议.md §2.3 */
constexpr std::uint32_t k_silence_ms = 200U;          /* 0x05 完成静默窗口 */
constexpr std::uint32_t k_reset_delay_ms = 50U;       /* 0x06/0x07 应答后复位 */
constexpr std::uint32_t k_max_rounds = 10U;           /* 补发轮次上限 */
constexpr std::uint32_t k_slot_bytes = 1024U;
constexpr std::uint32_t k_words_per_slot = k_slot_bytes / 4U;

/* 0x04/0x05 结果码（docs/②架构契约/④远程升级协议.md §4.5、§9.1） */
constexpr std::uint32_t k_e_ok = 0x00000000U;
constexpr std::uint32_t k_e_erase = 0x00000001U;
constexpr std::uint32_t k_e_no_space = 0x00000002U;
constexpr std::uint32_t k_e_size = 0x00000003U;
constexpr std::uint32_t k_e_ver = 0x00000004U;
constexpr std::uint32_t k_e_downgrade = 0x00000005U;
constexpr std::uint32_t k_e_state = 0x00000007U;
constexpr std::uint32_t k_e_crc_decl = 0x00000008U;
constexpr std::uint32_t k_e_flash = 0x00000009U;
constexpr std::uint32_t k_sentinel = 0xFFFFFFFFU;

/* 0x02 结果码（docs/②架构契约/④远程升级协议.md §4.3，与 0x04 命名空间不共用） */
constexpr std::uint32_t k_ip_ok = 0x00000000U;
constexpr std::uint32_t k_ip_param = 0x00000001U;
constexpr std::uint32_t k_ip_flash = 0x00000002U;

struct Ver
{
    std::uint32_t maj{0U};
    std::uint32_t min{0U};
    std::uint32_t pat{0U};
    bool ok{false};
};

/* "MAJOR.MINOR.PATCH"，ASCII，NUL 填充；合法字符 0-9 与 '.'（docs/②架构契约/③Flash分区与Bootloader.md §10.1） */
Ver parse_version(const std::uint8_t s[32])
{
    Ver v;
    std::uint32_t part[3] = {};
    std::uint32_t part_idx = 0U;
    bool any = false;

    for (std::uint32_t i = 0U; (i < 32U) && (s[i] != 0U); i++)
    {
        const std::uint8_t c = s[i];

        any = true;
        if ((c >= '0') && (c <= '9'))
        {
            part[part_idx] = part[part_idx] * 10U + (std::uint32_t)(c - '0');
            if (part[part_idx] > 999U)
            {
                return v; /* 溢出按非法 */
            }
        }
        else if ((c == '.') && (part_idx < 2U))
        {
            part_idx++;
        }
        else
        {
            return v; /* 前导 +-、空格、多余点号等均非法 */
        }
    }
    if (!any || (part_idx != 2U))
    {
        return v;
    }
    v.maj = part[0];
    v.min = part[1];
    v.pat = part[2];
    v.ok = true;
    return v;
}

int compare_version(const Ver &a, const Ver &b)
{
    if (a.maj != b.maj)
    {
        return (a.maj > b.maj) ? 1 : -1;
    }
    if (a.min != b.min)
    {
        return (a.min > b.min) ? 1 : -1;
    }
    if (a.pat != b.pat)
    {
        return (a.pat > b.pat) ? 1 : -1;
    }
    return 0;
}

std::uint32_t ip_to_word(const std::uint8_t ip[4])
{
    return ((std::uint32_t)ip[0] << 24) | ((std::uint32_t)ip[1] << 16) | ((std::uint32_t)ip[2] << 8) |
           (std::uint32_t)ip[3];
}

void word_to_ip(std::uint32_t w, std::uint8_t ip[4])
{
    ip[0] = (std::uint8_t)((w >> 24) & 0xFFU);
    ip[1] = (std::uint8_t)((w >> 16) & 0xFFU);
    ip[2] = (std::uint8_t)((w >> 8) & 0xFFU);
    ip[3] = (std::uint8_t)(w & 0xFFU);
}

bool ip_valid(std::uint32_t w)
{
    return (w != 0U) && (w != 0xFFFFFFFFU);
}

bool mask_valid(std::uint32_t w)
{
    const std::uint32_t inv = ~w;

    return ((inv + 1U) & inv) == 0U; /* 连续前缀 */
}

void version_to_words(const std::uint8_t s[32], std::uint32_t out[8])
{
    for (std::uint32_t i = 0U; i < 8U; i++)
    {
        out[i] = ((std::uint32_t)s[i * 4U] << 24) | ((std::uint32_t)s[i * 4U + 1U] << 16) |
                 ((std::uint32_t)s[i * 4U + 2U] << 8) | (std::uint32_t)s[i * 4U + 3U];
    }
}

void words_to_version(const std::uint32_t in[8], std::uint8_t s[32])
{
    for (std::uint32_t i = 0U; i < 8U; i++)
    {
        s[i * 4U] = (std::uint8_t)((in[i] >> 24) & 0xFFU);
        s[i * 4U + 1U] = (std::uint8_t)((in[i] >> 16) & 0xFFU);
        s[i * 4U + 2U] = (std::uint8_t)((in[i] >> 8) & 0xFFU);
        s[i * 4U + 3U] = (std::uint8_t)(in[i] & 0xFFU);
    }
}

bool version_empty(const std::uint8_t s[32])
{
    for (std::uint32_t i = 0U; i < 32U; i++)
    {
        if (s[i] != 0U)
        {
            return false;
        }
    }
    return true;
}

/* 内部错误码（docs/②架构契约/④远程升级协议.md §9.2，只落 BOOTMETA.last_error 不上线） */
constexpr std::uint16_t k_err_unsupported = 0x0107U;
constexpr std::uint16_t k_err_timeout = 0x0108U;

} // namespace

void Session::init(Role role, Transport *transport)
{
    role_ = role;
    transport_ = transport;
    apply_ip_ = nullptr;
    owner_active_ = false;
    completion_armed_ = false;
    reset_pending_ = false;
    session_start_ms_ = 0U;
    last_activity_ms_ = 0U;
    last_frame_ms_ = 0U;
    reset_due_ms_ = 0U;
    resend_rounds_ = 0U;
    max_frames_ = 0U;
    stg_size_ = 0U;
    stg_crc_decl_ = 0U;
    has_declared_crc_ = false;
    std::memset(stg_version_, 0, sizeof(stg_version_));
    std::memset(bitmap_, 0, sizeof(bitmap_));
}

const Session::HandlerFn Session::s_handlers[8] = {
    nullptr,                    /* 0 */
    &Session::h_report_ip,      /* 0x01 */
    &Session::h_set_ip,         /* 0x02 */
    &Session::h_report_status,  /* 0x03 */
    &Session::h_prepare,        /* 0x04 */
    &Session::h_transfer,       /* 0x05 */
    &Session::h_enter_recovery, /* 0x06 */
    &Session::h_reboot,         /* 0x07 */
};

void Session::reply(std::uint32_t ack_cmd, const std::uint32_t *data, std::uint16_t len)
{
    if (transport_ == nullptr)
    {
        return;
    }

    m_reply_.seq = 0U;
    m_reply_.cmd = ack_cmd;
    m_reply_.len = len;
    for (std::uint16_t i = 0U; i < len; i++)
    {
        m_reply_.data[i] = data[i];
    }

    std::uint8_t buf[IAP_FRAME_MAX_BYTES] = {};
    const std::uint32_t n = parser_instance().encode(m_reply_, buf, sizeof(buf));

    if (n != 0U)
    {
        (void)transport_->send(buf, n);
    }
}

void Session::on_datagram(const std::uint8_t *buf, std::uint32_t nbytes)
{
    if ((transport_ == nullptr) || (buf == nullptr) || (nbytes < IAP_FRAME_MIN_BYTES))
    {
        return;
    }

    const ParseResult r = parser_instance().parse(buf, nbytes, m_req_);

    if (r != ParseResult::Ok)
    {
        return; /* 帧头/长度/CRC 错：丢弃不应答（docs/②架构契约/④远程升级协议.md §3.3） */
    }

    const std::uint32_t n = m_req_.cmd & 0xFFU;
    const std::uint32_t dir = (m_req_.cmd >> 16) & 0xFFFFU;

    /* 只接受 0x4Bxx（0E）与 0x0000xx（旧工具）；B4xx 方向位错误 → 丢弃 */
    if ((n == 0U) || (n > 7U) || ((dir != 0x4BU) && (dir != 0U)))
    {
        return;
    }
    if (s_handlers[n] == nullptr)
    {
        return;
    }

    last_activity_ms_ = transport_->now_ms();
    (this->*s_handlers[n])(m_req_);
}

err_t Session::exec_cmd(std::uint8_t cmd)
{
    const std::uint8_t n = cmd & 0x7U;

    if ((n == 0U) || (s_handlers[n] == nullptr))
    {
        return ERR_UNSUPPORTED;
    }
    (this->*s_handlers[n])(m_req_);

    return ERR_OK;
}

void Session::h_report_ip(const Frame & /*req*/)
{
    dev_param_t p = {};
    (void)dev::Param::instance().load(p);

    const std::uint32_t data[4] = {
        ip_to_word(p.ip),
        ip_to_word(p.mask),
        ip_to_word(p.gw),
        p.tcp_port,
    };
    reply(IAP_CMD_ACK_BASE + IAP_CMD_REPORT_IP, data, 4U);
}

void Session::h_set_ip(const Frame &req)
{
    if (req.len != 4U)
    {
        return;
    }
    if (owner_active_)
    {
        return; /* 下载会话中丢弃、不应答（docs/②架构契约/③Flash分区与Bootloader.md §7.6，Flash 并发保护） */
    }

    const std::uint32_t ip_w = req.data[0];
    const std::uint32_t mask_w = req.data[1];
    const std::uint32_t gw_w = req.data[2];
    const std::uint32_t port_w = req.data[3];

    if (((port_w >> 16) != 0U) || !ip_valid(ip_w) || !mask_valid(mask_w) || !ip_valid(gw_w))
    {
        reply(IAP_CMD_ACK_BASE + IAP_CMD_SET_IP, &k_ip_param, 1U);
        return;
    }

    dev_param_t p = {};
    (void)dev::Param::instance().load(p);

    std::uint8_t ip[4] = {};
    std::uint8_t mask[4] = {};
    std::uint8_t gw[4] = {};
    word_to_ip(ip_w, ip);
    word_to_ip(mask_w, mask);
    word_to_ip(gw_w, gw);

    const bool same = (std::memcmp(p.ip, ip, 4U) == 0) && (std::memcmp(p.mask, mask, 4U) == 0) &&
                      (std::memcmp(p.gw, gw, 4U) == 0) && (p.tcp_port == (std::uint16_t)port_w);

    if (!same)
    {
        std::memcpy(p.ip, ip, 4U);
        std::memcpy(p.mask, mask, 4U);
        std::memcpy(p.gw, gw, 4U);
        p.tcp_port = (std::uint16_t)port_w; /* udp_port 保持 10011 不变（docs/②架构契约/④远程升级协议.md §11） */

        if (dev::Param::instance().save(p) != ERR_OK)
        {
            reply(IAP_CMD_ACK_BASE + IAP_CMD_SET_IP, &k_ip_flash, 1U);
            return;
        }
        hal::Log::write(hal::Log::Level::Info, "iap", "set ip %u.%u.%u.%u port %u", ip[0], ip[1], ip[2], ip[3],
                        (unsigned)port_w);
    }

    if (apply_ip_ != nullptr)
    {
        apply_ip_(ip, mask, gw);
    }
    reply(IAP_CMD_ACK_BASE + IAP_CMD_SET_IP, &k_ip_ok, 1U);
}

void Session::h_report_status(const Frame & /*req*/)
{
    dev_bootmeta_t m = {};
    (void)dev::BootMeta::instance().read(m);

    std::uint32_t state = 0U;
    switch (m.update_sta)
    {
    case BOOT_STATE_IDLE:
        state = 0U;
        break;
    case BOOT_STATE_RECOVERY_REQ:
    case BOOT_STATE_DOWNLOADING:
    case BOOT_STATE_STAGED:
    case BOOT_STATE_INSTALLING:
        state = 1U;
        break;
    default: /* FAILED / ROLLBACK */
        state = 2U;
        break;
    }

    std::uint32_t data[11] = {};
    data[0] = m.app_size; /* 字节（D2） */
    data[1] = m.app_crc32;
    version_to_words(m.app_version, &data[2]);
    data[10] = state;
    reply(IAP_CMD_ACK_BASE + IAP_CMD_REPORT_STATUS, data, 11U);
}

void Session::h_prepare(const Frame &req)
{
    const bool fold = (req.len == 1U);

    if (role_ != Role::Recovery)
    {
        const std::uint32_t code = fold ? k_e_erase : k_e_state;
        reply(IAP_CMD_ACK_BASE + IAP_CMD_PREPARE, &code, 1U);
        return;
    }

    if ((req.len != 1U) && (req.len != 2U) && (req.len != 3U) && (req.len != 11U))
    {
        reply(IAP_CMD_ACK_BASE + IAP_CMD_PREPARE, &k_e_size, 1U);
        return;
    }

    const std::uint32_t size_words = req.data[0];
    if ((size_words == 0U) || (size_words > (APP_SIZE / 4U)))
    {
        const std::uint32_t code = fold ? k_e_erase : k_e_size;
        reply(IAP_CMD_ACK_BASE + IAP_CMD_PREPARE, &code, 1U);
        return;
    }
    const std::uint32_t image_size = size_words * 4U;

    std::uint8_t version[32] = {};
    if (req.len == 11U)
    {
        words_to_version(&req.data[3], version);
        if (!version_empty(version) && !parse_version(version).ok)
        {
            const std::uint32_t code = fold ? k_e_erase : k_e_ver;
            reply(IAP_CMD_ACK_BASE + IAP_CMD_PREPARE, &code, 1U);
            return;
        }
    }

    const std::uint32_t flags = (req.len >= 3U) ? req.data[2] : 0U;
    const bool allow_downgrade = (flags & 0x01U) != 0U;
    const bool force_reinstall = (flags & 0x02U) != 0U;

    /* 版本/降级判定（D5：唯一判定点在 Recovery；docs/②架构契约/④远程升级协议.md §4.5） */
    dev_bootmeta_t m = {};
    (void)dev::BootMeta::instance().read(m);
    if (!version_empty(version) && (m.app_size != 0U) && !version_empty(m.app_version))
    {
        const Ver cur = parse_version(m.app_version);
        const Ver next = parse_version(version);

        if (cur.ok && next.ok)
        {
            const int cmp = compare_version(next, cur);

            if ((cmp < 0) && !allow_downgrade)
            {
                const std::uint32_t code = fold ? k_e_erase : k_e_downgrade;
                reply(IAP_CMD_ACK_BASE + IAP_CMD_PREPARE, &code, 1U);
                return;
            }
            if ((cmp == 0) && !force_reinstall)
            {
                const std::uint32_t code = fold ? k_e_erase : k_e_state;
                reply(IAP_CMD_ACK_BASE + IAP_CMD_PREPARE, &code, 1U);
                return;
            }
        }
    }

    /* 擦 Staging：ceil(image_size/4KB) 扇区；逐扇区喂狗（docs/②架构契约/④远程升级协议.md §4.5） */
    const std::uint32_t sectors = (image_size + (PL_FLASH_SECTOR_SIZE - 1U)) / PL_FLASH_SECTOR_SIZE;
    for (std::uint32_t i = 0U; i < sectors; i++)
    {
        if (hal::Flash::erase(STAGING_BASE + i * PL_FLASH_SECTOR_SIZE, PL_FLASH_SECTOR_SIZE) != ERR_OK)
        {
            reply(IAP_CMD_ACK_BASE + IAP_CMD_PREPARE, &k_e_erase, 1U); /* E_ERASE（0E 定义 0/1） */
            return;
        }
        hal::Iwdg::feed();
    }

    /* 落盘 DOWNLOADING + stg_*（先写记录再动作的逆序：擦完即写，掉电由状态恢复）。
       新镜像取代旧 App：清除上一轮 App 的未确认标记与失败计数，否则 Boot 的
       "连续未确认 → 回滚"分支会先于 STAGED 安装判定命中（板上实证）。 */
    m.flags &= ~BOOT_FLAG_APP_UNCONFIRMED;
    m.fail_count = 0U;
    m.update_sta = BOOT_STATE_DOWNLOADING;
    m.stg_size = image_size;
    m.stg_crc32 = 0U;
    m.last_error = 0U;
    std::memset(m.stg_version, 0, sizeof(m.stg_version));
    has_declared_crc_ = (req.len >= 2U);
    stg_crc_decl_ = has_declared_crc_ ? req.data[1] : 0U;
    m.stg_crc32 = stg_crc_decl_;
    if (req.len == 11U)
    {
        std::memcpy(m.stg_version, version, sizeof(m.stg_version));
    }
    if (dev::BootMeta::instance().write(m) != ERR_OK)
    {
        const std::uint32_t code = fold ? k_e_erase : k_e_flash;
        reply(IAP_CMD_ACK_BASE + IAP_CMD_PREPARE, &code, 1U);
        return;
    }

    /* 会话建立 */
    owner_active_ = true;
    completion_armed_ = false;
    resend_rounds_ = 0U;
    max_frames_ = (std::uint16_t)((image_size + k_slot_bytes - 1U) / k_slot_bytes);
    stg_size_ = image_size;
    std::memcpy(stg_version_, version, sizeof(stg_version_));
    std::memset(bitmap_, 0, sizeof(bitmap_));
    session_start_ms_ = transport_->now_ms();
    last_activity_ms_ = session_start_ms_;
    last_frame_ms_ = 0U;

    hal::Log::write(hal::Log::Level::Info, "iap", "prepare %lu bytes %u frames crc %08lx", (unsigned long)image_size,
                    (unsigned)max_frames_, (unsigned long)stg_crc_decl_);
    reply(IAP_CMD_ACK_BASE + IAP_CMD_PREPARE, &k_e_ok, 1U);
}

void Session::h_transfer(const Frame &req)
{
    if (role_ != Role::Recovery)
    {
        reply(IAP_CMD_ACK_BASE + IAP_CMD_TRANSFER, &k_sentinel, 1U);
        return;
    }
    if (!owner_active_)
    {
        return; /* 0x05 前无 0x04：丢弃（docs/②架构契约/④远程升级协议.md §6.7） */
    }

    const std::uint32_t seq = req.seq;
    const std::uint32_t len = req.len;

    if ((seq == 0U) || (seq > max_frames_) || (len == 0U) || (len > IAP_FRAME_MAX_PAYLOAD))
    {
        return;
    }
    if (seq < max_frames_)
    {
        if (len != k_words_per_slot)
        {
            return; /* 非末帧必须 256 word */
        }
    }
    else
    {
        if (len != (stg_size_ / 4U) - (max_frames_ - 1U) * k_words_per_slot)
        {
            return; /* 末帧长度必须等于剩余 word 数 */
        }
    }

    rx_frames_++; /* 有效数据帧（含重复帧）：RUN 灯按帧同步闪烁 */

    const std::uint32_t bit = seq - 1U;
    if ((bitmap_[bit / 8U] & (std::uint8_t)(1U << (bit % 8U))) != 0U)
    {
        last_frame_ms_ = transport_->now_ms(); /* 重复帧：忽略载荷，但重置静默定时器 */
        return;
    }

    const err_t err = hal::Flash::write(STAGING_BASE + bit * k_slot_bytes, req.data, len * 4U);
    if (err != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "iap", "flash write seq %lu failed %d", (unsigned long)seq, (int)err);
        abort_session(0x0009U); /* E_FLASH（docs/②架构契约/④远程升级协议.md §9.1，具体码只落 last_error） */
        reply(IAP_CMD_ACK_BASE + IAP_CMD_TRANSFER, &k_sentinel, 1U);
        return;
    }
    hal::Iwdg::feed();

    bitmap_[bit / 8U] |= (std::uint8_t)(1U << (bit % 8U));
    last_frame_ms_ = transport_->now_ms();
    if (seq == max_frames_)
    {
        completion_armed_ = true;
    }
}

void Session::eval_completion()
{
    /* bitmap 0..max_frames_-1 全覆盖判定（docs/②架构契约/④远程升级协议.md §6.4） */
    bool full = true;
    for (std::uint16_t i = 0U; i < max_frames_; i++)
    {
        if ((bitmap_[i / 8U] & (std::uint8_t)(1U << (i % 8U))) == 0U)
        {
            full = false;
            break;
        }
    }

    if (!full)
    {
        std::uint32_t missing[IAP_FRAME_MAX_PAYLOAD] = {};
        std::uint16_t n = 0U;

        for (std::uint16_t i = 0U; i < max_frames_; i++)
        {
            if ((bitmap_[i / 8U] & (std::uint8_t)(1U << (i % 8U))) == 0U)
            {
                missing[n++] = i + 1U; /* 1-based seq（D3） */
            }
        }
        resend_rounds_++;
        if (resend_rounds_ > k_max_rounds)
        {
            hal::Log::write(hal::Log::Level::Err, "iap", "resend rounds exceeded");
            abort_session(k_err_timeout);
            reply(IAP_CMD_ACK_BASE + IAP_CMD_TRANSFER, &k_sentinel, 1U);
            return;
        }
        hal::Log::write(hal::Log::Level::Warn, "iap", "missing %u frames round %u", (unsigned)n,
                        (unsigned)resend_rounds_);
        reply(IAP_CMD_ACK_BASE + IAP_CMD_TRANSFER, missing, n);
        return;
    }

    /* 整片 CRC 复算（docs/②架构契约/④远程升级协议.md §6.4） */
    hal::Iwdg::feed();
    const std::uint32_t crc = crc32_words_be(reinterpret_cast<const std::uint32_t *>(STAGING_BASE), stg_size_ / 4U);

    if (has_declared_crc_ && (crc != stg_crc_decl_))
    {
        hal::Log::write(hal::Log::Level::Err, "iap", "crc mismatch got %08lx want %08lx", (unsigned long)crc,
                        (unsigned long)stg_crc_decl_);
        abort_session(k_e_crc_decl);
        reply(IAP_CMD_ACK_BASE + IAP_CMD_TRANSFER, &k_sentinel, 1U);
        return;
    }

    dev_bootmeta_t m = {};
    (void)dev::BootMeta::instance().read(m);
    m.update_sta = BOOT_STATE_STAGED;
    m.stg_size = stg_size_;
    m.stg_crc32 = crc;
    std::memcpy(m.stg_version, stg_version_, sizeof(m.stg_version));
    m.last_error = 0U;
    if (dev::BootMeta::instance().write(m) != ERR_OK)
    {
        hal::Log::write(hal::Log::Level::Err, "iap", "meta STAGED write failed");
        abort_session(0x0009U); /* E_FLASH */
        reply(IAP_CMD_ACK_BASE + IAP_CMD_TRANSFER, &k_sentinel, 1U);
        return;
    }

    hal::Log::write(hal::Log::Level::Info, "iap", "staged %lu bytes crc %08lx", (unsigned long)stg_size_,
                    (unsigned long)crc);
    owner_active_ = false;
    completion_armed_ = false;
    reply(IAP_CMD_ACK_BASE + IAP_CMD_TRANSFER, nullptr, 0U); /* 空列表：全部收到 */
}

void Session::abort_session(std::uint32_t last_error)
{

    if (owner_active_)
    {
        dev_bootmeta_t m = {};
        (void)dev::BootMeta::instance().read(m);
        if ((m.update_sta == BOOT_STATE_DOWNLOADING) || (m.update_sta == BOOT_STATE_STAGED))
        {
            m.update_sta = BOOT_STATE_FAILED;
            m.last_error = (std::uint16_t)last_error;
            (void)dev::BootMeta::instance().write(m);
        }
    }
    owner_active_ = false;
    completion_armed_ = false;
}

void Session::h_enter_recovery(const Frame & /*req*/)
{
    if (role_ == Role::Recovery)
    {
        /* 已在 Recovery：只应答，什么也不做（0E） */
        reply(IAP_CMD_ACK_BASE + IAP_CMD_ENTER_RECOVERY, nullptr, 0U);
        return;
    }

    /* App：DR0=0xDEAD（快路径）+ BOOTMETA.RECOVERY_REQ（掉电保持），docs/②架构契约/④远程升级协议.md §4.7 */
    (void)hal::Rtc::write(0U, hal::Rtc::kDead);
    dev_bootmeta_t m = {};
    (void)dev::BootMeta::instance().read(m);
    m.update_sta = BOOT_STATE_RECOVERY_REQ;
    (void)dev::BootMeta::instance().write(m);

    reply(IAP_CMD_ACK_BASE + IAP_CMD_ENTER_RECOVERY, nullptr, 0U);
    reset_pending_ = true;
    reset_due_ms_ = transport_->now_ms() + k_reset_delay_ms;
    hal::Log::write(hal::Log::Level::Info, "iap", "enter recovery, reset in %lu ms", (unsigned long)k_reset_delay_ms);
}

void Session::h_reboot(const Frame & /*req*/)
{
    reply(IAP_CMD_ACK_BASE + IAP_CMD_REBOOT, nullptr, 0U);
    reset_pending_ = true;
    reset_due_ms_ = transport_->now_ms() + k_reset_delay_ms;
}

void Session::poll()
{
    if (transport_ == nullptr)
    {
        return;
    }
    const std::uint32_t now = transport_->now_ms();

    if (reset_pending_ && ((std::int32_t)(now - reset_due_ms_) >= 0))
    {
        reset_pending_ = false;
        hal::ClockTree::instance().reset();
        for (;;)
        {
        }
    }

    if (owner_active_)
    {
        if ((std::int32_t)(now - last_activity_ms_) >= (std::int32_t)k_idle_timeout_ms)
        {
            hal::Log::write(hal::Log::Level::Warn, "iap", "session idle timeout");
            abort_session(k_err_timeout);
        }
        else if ((std::int32_t)(now - session_start_ms_) >= (std::int32_t)k_total_timeout_ms)
        {
            hal::Log::write(hal::Log::Level::Err, "iap", "session total timeout");
            abort_session(k_err_timeout);
        }
    }

    if (completion_armed_ && ((std::int32_t)(now - last_frame_ms_) >= (std::int32_t)k_silence_ms))
    {
        eval_completion();
    }
}

} // namespace iap
