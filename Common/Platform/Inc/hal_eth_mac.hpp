/**
 * @file    hal_eth_mac.hpp
 * @brief   hal::EthMac：CH32V407 内置 MAC 驱动（M12-b 本体类化）
 *
 * 契约（改错静默致现场故障）：① MDI（U2.42-45）是 PHY 专用模拟脚，固件不配置
 * GPIO；② 描述符与缓冲全部放 .bss 且 4 字节对齐，禁止放 Flash；③ ISR 内不分
 * 配 pbuf、不调 LwIP、不打印日志；④ transmit 不阻塞，无空闲描述符返回
 * ERR_BUSY；⑤ receive/transmit 只在任务上下文调用。
 * 详见 docs/②架构契约/②接口契约.md §2.9
 */

#pragma once

#include <cstdint>

#include "err_code.h"

namespace hal
{

class EthPhy;

/** @brief 链路状态；Down 之外为自协商结果（Up10/Up100 不区分半/全双工）。 */
enum class LinkState : std::uint8_t
{
    Down = 0U,
    Up10,
    Up100
};

/** @brief 网络底层健康故障码；HealthInfo.fault 的取值，非 Ok 由上层热重启。 */
enum class HealthFault : std::uint8_t
{
    Ok = 0U,
    RxStall,
    TxStall,
    Phy,
    DmaFatal
};

struct HealthInfo
{
    HealthFault fault; /**< 契约升级：定宽 enum class 直入（sizeof 不变） */
    std::uint32_t count;
};

/** @brief 链路状态变化回调（任务上下文）；参数为当前链路状态。 */
using LinkCb = void (*)(LinkState state, void *ctx);
/** @brief 收到帧回调（ISR 上下文，只允许投事件）。 */
using RxReadyCb = void (*)(void *ctx);

/**
 * @brief L3：MAC 寄存器/描述符环/DMA 引擎。
 *
 * 实现拆两个编译单元：hal_eth_mac.cpp（时钟/MAC 配置/启停/分段重启/链路）与
 * hal_eth_mac_dma.cpp（描述符环/收发/DMA 状态/健康检查/中断）。PHY 细节在
 * hal::EthPhy（本类经 friend 访问其内部接口）。
 */
class EthMac
{
  public:
    static EthMac &instance();

    static constexpr std::uint32_t k_frame_buf_size = 1536U; /**< 单帧容量；超长截断 */
    static constexpr std::uint32_t k_rx_desc_count = 32U;    /**< RX 环深（批量收发策略） */
    static constexpr std::uint32_t k_tx_desc_count = 4U;     /**< TX 环深（峰值在途 ×2） */

    /** @brief initcall 占位：无操作，配置由 setup() 完成；幂等。 */
    void init();

    /**
     * @brief  配置并初始化 MAC/PHY 与描述符环；不启动收发、不等待链路。
     * @param  mac  以太网字节序 MAC；非 NULL。
     * @return ERR_OK / ERR_PARAM / ERR_IO（HSE/ETHPLL 超时或 PHY 无响应）。
     * @note   重复调用幂等（已 setup 直接返回 ERR_OK）。
     */
    err_t setup(const std::uint8_t mac[6]);

    /**
     * @brief  启动 DMA 收发与中断，等待链路建立。
     * @return ERR_OK；链路 3s 未建立返回 ERR_TIMEOUT（MAC 保持运行，插线后可恢复）。
     */
    err_t start();

    /** @brief 停止收发并关中断；幂等。 */
    err_t stop();

    /**
     * @brief  分段重建：开始（停 DMA、关中断、置链路 down）。
     * @return ERR_OK / ERR_STATE（已有重建在进行）。任务上下文调用。
     */
    err_t restart_begin();

    /**
     * @brief  分段重建：推进一步（每步 ≤10ms，不等待自协商）。
     * @return ERR_BUSY=进行中；ERR_OK=完成（DMA 已启动）；其它=失败。
     */
    err_t restart_step();

    /** @brief 读回当前 MAC 地址。 */
    err_t get_mac(std::uint8_t mac[6]);

    /** @brief 查询缓存链路状态（不访问 PHY）。 */
    LinkState link_state() const;

    /** @brief 返回链路速率 Mbps；无链路返回 0。 */
    std::uint32_t link_mbps() const;

    /** @brief 当前链路是否为全双工。 */
    bool link_full_duplex() const;

    /** @brief 网络底层健康检查：RX/TX 描述符、DMA 错误位、PHY SMI。任务上下文 1s 周期。 */
    HealthInfo health_poll();

    /** @brief 轮询链路状态（5Hz 节流）；变化时更新缓存并调用链路回调。任务上下文。 */
    void poll_link();

    /**
     * @brief  主循环调用：扫描描述符环取走一帧到 buf，并把描述符归还 DMA。
     * @param  buf  接收缓冲，至少 k_frame_buf_size 字节。
     * @param  len  输出帧长（仅成功时写入）。
     * @return ERR_OK（len 输出帧长）/ERR_NOT_FOUND（无帧）/ERR_PARAM/ERR_STATE（未 setup）。
     */
    err_t receive(void *buf, std::uint16_t &len);

    /**
     * @brief  非阻塞发送一帧（不含 FCS）。
     * @param  len  帧长 14..k_frame_buf_size。
     * @return ERR_OK / ERR_PARAM / ERR_BUSY（无空闲描述符）/ ERR_STATE（无链路）。
     */
    err_t transmit(const void *buf, std::uint16_t len);

    /** @brief 返回 RX 环中已完成描述符个数（诊断用）。 */
    std::uint32_t rx_pending() const;

    /** @brief 注册链路状态回调；重复注册覆盖（ctx 可 NULL）。 */
    void set_link_cb(LinkCb cb, void *ctx);

    /** @brief 注册收到帧回调（ISR 上下文，只允许投事件）；ctx 可为 NULL。 */
    void set_rx_ready_cb(RxReadyCb cb, void *ctx);

    /** @brief ETH 中断入口（供 C 链接 ISR 调用）；仅清标志并投收包就绪事实。 */
    static void on_isr();

  private:
    EthMac() = default;
    friend class EthPhy;

    struct Desc
    {
        volatile std::uint32_t status;         /**< 状态（含 own 位） */
        volatile std::uint32_t ctrl_buf_size;  /**< 长度控制（RX 含 RCH） */
        volatile std::uint32_t buf1_addr;      /**< 缓冲地址 */
        volatile std::uint32_t next_desc_addr; /**< 下一描述符地址（链式） */
    };

    enum class ClockState : std::uint8_t
    {
        Idle = 0,
        HseCheck,
        PllOff,
        PllOffWait,
        PllOn,
        PllOnWait,
        Gpio,
        Done,
        Error,
    };
    enum class RestartState : std::uint8_t
    {
        Idle = 0,
        Clocks,
        HwReset,
        Desc,
        Phy,
        DmaStart,
        Done,
        Error,
    };

    static void clocks_begin();
    static int clocks_step(); /* 1=完成，0=进行中，-1=超时 */
    static err_t clocks_on();
    static void hw_reset();
    static void write_mac();
    static void apply_link_to_mac();
    static void set_link(LinkState link, bool full_duplex);
    static void notify_link(LinkState link);
    static bool setup_done();
    static LinkState link();
    static void desc_ring_init();
    static err_t dma_start();
    static void rx_resume_after_reclaim();
    static void count_log(std::uint32_t &counter, const char *what);

    /* ---- chip access ----：MAC/DMA 寄存器位（两个 .cpp 共用，单一定义） */
    static constexpr std::uint32_t k_maccr_re = 0x00000004U;  /* 接收使能 */
    static constexpr std::uint32_t k_maccr_te = 0x00000008U;  /* 发送使能 */
    static constexpr std::uint32_t k_maccr_dm = 0x00000800U;  /* 全双工 */
    static constexpr std::uint32_t k_maccr_fes = 0x00004000U; /* 100M */
    static constexpr std::uint32_t k_macffr_pcf_blockall = 0x00000040U;
    static constexpr std::uint32_t k_mmcrir_rgufm = 0x00020000U;
    static constexpr std::uint32_t k_mmcrir_rfcem = 0x00000020U;
    static constexpr std::uint32_t k_mmctimr_tgfm = 0x00200000U;
    static constexpr std::uint32_t k_dmabmr_sr = 0x00000001U; /* 软件复位 */
    static constexpr std::uint32_t k_dmabmr_pbl_32beat = 0x00002000U;
    static constexpr std::uint32_t k_dmabmr_rdp_32beat = 0x00400000U;
    static constexpr std::uint32_t k_dmabmr_usp = 0x00800000U;  /* 独立 PBL */
    static constexpr std::uint32_t k_dmaomr_sr = 0x00000002U;   /* 接收启停 */
    static constexpr std::uint32_t k_dmaomr_fugf = 0x00000040U; /* 转发短好帧 */
    static constexpr std::uint32_t k_dmaomr_fef = 0x00000080U;  /* 转发错误帧 */
    static constexpr std::uint32_t k_dmaomr_ftf = 0x00100000U;  /* 冲发送 FIFO */
    static constexpr std::uint32_t k_dmaomr_st = 0x00002000U;   /* 发送启停 */
    static constexpr std::uint32_t k_dmaomr_tsf = 0x00200000U;  /* 发送 store-and-forward */
    static constexpr std::uint32_t k_dmaier_tie = 0x00000001U;
    static constexpr std::uint32_t k_dmaier_rie = 0x00000040U;
    static constexpr std::uint32_t k_dmaier_rbuie = 0x00000080U;
    static constexpr std::uint32_t k_dmaier_aise = 0x00008000U;
    static constexpr std::uint32_t k_dmaier_nise = 0x00010000U;
    static constexpr std::uint32_t k_dma_flag_t = 0x00000001U;
    static constexpr std::uint32_t k_dma_flag_tbus = 0x00000004U;
    static constexpr std::uint32_t k_dma_flag_r = 0x00000040U;
    static constexpr std::uint32_t k_dma_flag_rbu = 0x00000080U;
    static constexpr std::uint32_t k_dma_flag_ais = 0x00008000U;
    static constexpr std::uint32_t k_dma_flag_nis = 0x00010000U;
    static constexpr std::uint32_t k_dmasr_fbes = 0x00002000U;
    static constexpr std::uint32_t k_dmasr_ebs = 0x03800000U;
    static constexpr std::uint32_t k_dmasr_rpss = 0x00000100U;
    static constexpr std::uint32_t k_dmasr_tpss = 0x00000002U;
    static constexpr std::uint32_t k_desc_own = 0x80000000U; /* 1=DMA 所有 */
    static constexpr std::uint32_t k_desc_tx_ic = 0x40000000U;
    static constexpr std::uint32_t k_desc_tx_ls = 0x20000000U;
    static constexpr std::uint32_t k_desc_tx_fs = 0x10000000U;
    static constexpr std::uint32_t k_desc_tx_tch = 0x00100000U;
    static constexpr std::uint32_t k_desc_rx_es = 0x00008000U;
    static constexpr std::uint32_t k_desc_rx_fs = 0x00000200U;
    static constexpr std::uint32_t k_desc_rx_ls = 0x00000100U;
    static constexpr std::uint32_t k_desc_rx_rch = 0x00004000U;
    static constexpr std::uint32_t k_desc_rx_fl_mask = 0x3FFF0000U;
    static constexpr std::uint32_t k_desc_rx_fl_shift = 16U;

    static std::uint8_t mac_[6];
    static LinkState link_;
    static bool link_full_duplex_;
    static LinkCb link_cb_;
    static void *link_cb_ctx_;
    static bool setup_done_;
    static bool started_;
    static volatile RxReadyCb rx_ready_cb_;
    static void *volatile rx_ready_ctx_;

    static Desc rx_desc_[k_rx_desc_count];
    static Desc tx_desc_[k_tx_desc_count];
    static std::uint8_t rx_buf_[k_rx_desc_count][k_frame_buf_size];
    static std::uint8_t tx_buf_[k_tx_desc_count][k_frame_buf_size];
    static Desc *tx_cur_;
    static Desc *rx_cur_;

    /* 诊断计数：风暴/错误路径可观测性（只在任务上下文递增/打印） */
    static std::uint32_t rx_rbu_;
    static std::uint32_t rx_err_;
    static std::uint32_t rx_runt_;
    static std::uint32_t tx_busy_;

    /* 健康监测/热自愈状态（任务上下文；ISR 只置标志） */
    static volatile bool rx_rbu_irq_;
    static volatile bool dma_fatal_;
    static std::uint32_t rx_progress_;
    static std::uint32_t rx_progress_last_;
    static std::uint32_t tx_stall_since_;
    static std::uint32_t rx_stall_since_;

    static ClockState clk_state_;
    static std::uint32_t clk_deadline_ms_;
    static RestartState rs_state_;
    static err_t rs_err_;
};

} // namespace hal

/* C 边界：lwIP 适配层（svc_net_lwip.cpp）不能包含本头（err_code.h 与 lwIP
   err_t 冲突），经这三个函数收发帧。 */
extern "C" std::int32_t eth_mac_receive_c(void *buf, std::uint16_t *len);
extern "C" std::int32_t eth_mac_transmit_c(const void *buf, std::uint16_t len);
extern "C" std::uint32_t eth_mac_rx_pending_c(void);
