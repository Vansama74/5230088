/**
 * @file    hal_eth_mac_dma.cpp
 * @brief   hal::EthMac 实现（DMA 面）：描述符环、收发、DMA 状态、健康检查、中断
 *
 * 契约见 hal_eth_mac.hpp 文件头；控制面（时钟/MAC 配置/启停/分段重启/链路）
 * 在 hal_eth_mac.cpp。收发只经任务上下文调用；ISR 仅清标志并投收包就绪事实。
 * 详见 docs/②架构契约/②接口契约.md §6.1
 */

#include "hal_eth_mac.hpp"

#include <cstddef>
#include <string.h>

#include "board_config.h"
#include "ch32v4x7.h"
#include "hal_eth_phy.hpp"
#include "hal_irq.hpp"
#include "hal_log.hpp"
#include "hal_tick.hpp"

namespace hal
{
namespace
{

constexpr std::uint32_t k_tx_stall_ms = 2000U; /* TX 描述符全占满判停滞 */
constexpr std::uint32_t k_rx_stall_ms = 3000U; /* RBU 挂起且无进展判停滞 */

} // namespace

/* 描述符与缓冲：.bss 静态分配、4 字节对齐。board_config 的 BOARD_ETH_*_DESC_COUNT
   是板级最小预留：大于环深说明容量预算与驱动策略不一致，编译期直接报错。 */
static_assert((BOARD_ETH_RX_DESC_COUNT) <= (EthMac::k_rx_desc_count),
              "BOARD_ETH_RX_DESC_COUNT exceeds EthMac::k_rx_desc_count");
static_assert((BOARD_ETH_TX_DESC_COUNT) <= (EthMac::k_tx_desc_count),
              "BOARD_ETH_TX_DESC_COUNT exceeds EthMac::k_tx_desc_count");

EthMac::Desc EthMac::rx_desc_[EthMac::k_rx_desc_count] __attribute__((aligned(4)));
EthMac::Desc EthMac::tx_desc_[EthMac::k_tx_desc_count] __attribute__((aligned(4)));
std::uint8_t EthMac::rx_buf_[EthMac::k_rx_desc_count][EthMac::k_frame_buf_size] __attribute__((aligned(4)));
std::uint8_t EthMac::tx_buf_[EthMac::k_tx_desc_count][EthMac::k_frame_buf_size] __attribute__((aligned(4)));

EthMac::Desc *EthMac::tx_cur_ = &EthMac::tx_desc_[0];
EthMac::Desc *EthMac::rx_cur_ = &EthMac::rx_desc_[0];

std::uint32_t EthMac::rx_rbu_ = 0U;
std::uint32_t EthMac::rx_err_ = 0U;
std::uint32_t EthMac::rx_runt_ = 0U;
std::uint32_t EthMac::tx_busy_ = 0U;

volatile bool EthMac::rx_rbu_irq_ = false;
volatile bool EthMac::dma_fatal_ = false;
std::uint32_t EthMac::rx_progress_ = 0U;
std::uint32_t EthMac::rx_progress_last_ = 0U;
std::uint32_t EthMac::tx_stall_since_ = 0U;
std::uint32_t EthMac::rx_stall_since_ = 0U;

volatile RxReadyCb EthMac::rx_ready_cb_ = nullptr;
void *volatile EthMac::rx_ready_ctx_ = nullptr;

void EthMac::count_log(std::uint32_t &counter, const char *what)
{
    counter++;
    if ((counter == 1U) || ((counter % 512U) == 0U))
    {
        hal::Log::write(hal::Log::Level::Warn, "eth", "%s %lu", what, (unsigned long)counter);
    }
}

/* RX 环满（RBU）后，在归还描述符之后清标志并写 DMARPDR 让 DMA 继续接收；
   与官方 ETH_RxPkt_ChainMode 的顺序一致（描述符先归还，DMA 才有空位）。 */
void EthMac::rx_resume_after_reclaim()
{
    if ((ETH->DMASR & k_dma_flag_rbu) != 0U)
    {
        ETH->DMASR = k_dma_flag_rbu;
        ETH->DMARPDR = 0U;
        count_log(rx_rbu_, "rx rbu resume");
    }
}

void EthMac::desc_ring_init()
{
    std::uint32_t i = 0U;

    for (i = 0U; i < k_rx_desc_count; i++)
    {
        rx_desc_[i].status = k_desc_own;
        rx_desc_[i].ctrl_buf_size = k_desc_rx_rch | k_frame_buf_size;
        rx_desc_[i].buf1_addr = reinterpret_cast<std::uint32_t>(&rx_buf_[i][0]);
        rx_desc_[i].next_desc_addr = reinterpret_cast<std::uint32_t>(&rx_desc_[(i + 1U) % k_rx_desc_count]);
    }

    for (i = 0U; i < k_tx_desc_count; i++)
    {
        tx_desc_[i].status = k_desc_tx_tch | k_desc_tx_ic;
        tx_desc_[i].ctrl_buf_size = 0U;
        tx_desc_[i].buf1_addr = reinterpret_cast<std::uint32_t>(&tx_buf_[i][0]);
        tx_desc_[i].next_desc_addr = reinterpret_cast<std::uint32_t>(&tx_desc_[(i + 1U) % k_tx_desc_count]);
    }

    ETH->DMARDLAR = reinterpret_cast<std::uint32_t>(&rx_desc_[0]);
    ETH->DMATDLAR = reinterpret_cast<std::uint32_t>(&tx_desc_[0]);
    rx_cur_ = &rx_desc_[0];
    tx_cur_ = &tx_desc_[0];
}

err_t EthMac::dma_start()
{
    std::uint32_t dmaomr = 0U;
    std::uint32_t flush_timeout = 0U;

    /* DMA 操作模式：与官方 ETH_Configuration 一致 —— TSF|FEF|FUGF
       （DTCEFD 位=0、无接收 store-and-forward，官方未开 RSF） */
    dmaomr = k_dmaomr_tsf | k_dmaomr_fugf | k_dmaomr_fef;
    ETH->DMAOMR = dmaomr;

    ETH->DMAIER |= (k_dmaier_nise | k_dmaier_aise | k_dmaier_rie | k_dmaier_rbuie | k_dmaier_tie);
    ETH->DMASR = 0xFFFFFFFFU;

    /* 启动顺序与官方 ETH_Start 一致：TE → 冲 TX FIFO（FTF，ST 置位前写，冲掉
       重启前残留帧）→ RE → ST → SR */
    ETH->MACCR |= k_maccr_te;
    ETH->DMAOMR |= k_dmaomr_ftf;
    while (((ETH->DMAOMR & k_dmaomr_ftf) != 0U) && (flush_timeout < 100000U))
    {
        flush_timeout++;
    }
    if (flush_timeout >= 100000U)
    {
        hal::Log::write(hal::Log::Level::Warn, "eth", "tx fifo flush timeout");
    }
    ETH->MACCR |= k_maccr_re;
    ETH->DMAOMR |= (k_dmaomr_st | k_dmaomr_sr);

    (void)hal::Irq::set_priority(static_cast<std::uint16_t>(ETH_IRQn), hal::IrqPrio::Eth);
    (void)hal::Irq::enable_irq(static_cast<std::uint16_t>(ETH_IRQn));

    return ERR_OK;
}

err_t EthMac::receive(void *buf, std::uint16_t &len)
{
    std::uint32_t status = 0U;
    std::uint32_t frame_len = 0U;

    if (buf == nullptr)
    {
        return ERR_PARAM;
    }
    if (!setup_done_)
    {
        return ERR_STATE; /* HSE 失效回退路径：描述符环未初始化，不得解析 */
    }

    status = rx_cur_->status;
    if ((status & k_desc_own) != 0U)
    {
        return ERR_NOT_FOUND; /* 无完成帧；RBU 在归还描述符后处理 */
    }

    rx_rbu_irq_ = false; /* 有完成帧：RX 队列已推进 */
    rx_progress_++;

    if (((status & (k_desc_rx_fs | k_desc_rx_ls)) != (k_desc_rx_fs | k_desc_rx_ls)) || ((status & k_desc_rx_es) != 0U))
    {
        /* 丢弃错误帧并归还描述符 */
        rx_cur_->status = k_desc_own;
        rx_cur_ = reinterpret_cast<Desc *>(rx_cur_->next_desc_addr);
        count_log(rx_err_, "rx error frame");
        rx_resume_after_reclaim();
        return ERR_IO;
    }

    frame_len = (status & k_desc_rx_fl_mask) >> k_desc_rx_fl_shift;
    /* 与官方一致：APCS=0 时 DMA 交付的帧长含 4 字节 FCS，统一减掉再交上层 */
    if (frame_len >= 4U)
    {
        frame_len -= 4U;
    }
    else
    {
        frame_len = 0U; /* 病态短帧按 runt 丢弃 */
    }
    if (frame_len > k_frame_buf_size)
    {
        frame_len = k_frame_buf_size; /* 超长截断 */
    }
    if (frame_len >= 60U)
    {
        (void)memcpy(buf, reinterpret_cast<const void *>(rx_cur_->buf1_addr), frame_len);
        len = static_cast<std::uint16_t>(frame_len);
    }

    rx_cur_->status = k_desc_own;
    rx_cur_ = reinterpret_cast<Desc *>(rx_cur_->next_desc_addr);

    if (frame_len < 60U)
    {
        count_log(rx_runt_, "rx runt");
        rx_resume_after_reclaim();
        return ERR_IO; /* 已归还描述符：按错误帧处理，批量继续 */
    }
    rx_resume_after_reclaim();
    return ERR_OK;
}

err_t EthMac::transmit(const void *buf, std::uint16_t len)
{
    std::uint32_t irq_state = 0U;

    if ((buf == nullptr) || (len < 14U) || (len > k_frame_buf_size))
    {
        return ERR_PARAM;
    }
    if (link_ == LinkState::Down)
    {
        return ERR_STATE;
    }

    /* 每次调用占用一个空闲描述符并前移 tx_cur_：连续调用即可在同一轮内
       填满多个描述符（批量发送），环满后返回 ERR_BUSY 由上层丢帧/重试。
       取描述符+提交状态放在临界区内，保证 tx_cur_ 与 OWN 位不会被并发推进
       （NO_SYS=1 下发送只在任务上下文，临界区同时覆盖链路状态变化路径）。 */
    irq_state = hal::Irq::save();
    if ((tx_cur_->status & k_desc_own) != 0U)
    {
        hal::Irq::restore(irq_state);
        count_log(tx_busy_, "tx busy");
        return ERR_BUSY; /* 无空闲描述符 */
    }

    (void)memcpy(reinterpret_cast<void *>(tx_cur_->buf1_addr), buf, static_cast<std::size_t>(len));
    tx_cur_->ctrl_buf_size = static_cast<std::uint32_t>(len);
    tx_cur_->status = k_desc_tx_tch | k_desc_tx_ic | k_desc_tx_fs | k_desc_tx_ls | k_desc_own;
    tx_cur_ = reinterpret_cast<Desc *>(tx_cur_->next_desc_addr);
    hal::Irq::restore(irq_state);

    ETH->DMASR = k_dma_flag_tbus; /* 清 TBUS 并写 DMATPDR 唤醒发送轮询（官方惯例） */
    ETH->DMATPDR = 0U;

    return ERR_OK;
}

std::uint32_t EthMac::rx_pending() const
{
    Desc *desc = rx_cur_;
    std::uint32_t n = 0U;

    if (!setup_done_)
    {
        return 0U; /* 环未建立（HSE 失效回退路径）：.bss 全 0 不得当成完成帧 */
    }

    /* 环按 FIFO 推进：完成的描述符从 rx_cur_ 起连续，遇到仍归 DMA 的就停。
       批量取帧用它决定本轮还能取几帧（比全环扫描更省，且语义就是「可消费数」）。 */
    while ((n < k_rx_desc_count) && ((desc->status & k_desc_own) == 0U))
    {
        n++;
        desc = reinterpret_cast<Desc *>(desc->next_desc_addr);
    }

    return n;
}

HealthInfo EthMac::health_poll()
{
    std::uint32_t now = 0U;
    std::uint32_t tx_busy = 0U;
    std::uint32_t i = 0U;
    bool link_up = false;

    if (!setup_done_ || !started_)
    {
        return HealthInfo{HealthFault::Ok, 0U};
    }

    if (dma_fatal_)
    {
        dma_fatal_ = false;
        return HealthInfo{HealthFault::DmaFatal, 0U};
    }

    now = hal::Tick::ms();
    link_up = (link_ != LinkState::Down);

    if ((ETH->DMASR & (k_dmasr_fbes | k_dmasr_ebs | k_dmasr_rpss | k_dmasr_tpss)) != 0U)
    {
        return HealthInfo{HealthFault::DmaFatal, 0U};
    }

    for (i = 0U; i < k_tx_desc_count; i++)
    {
        if ((tx_desc_[i].status & k_desc_own) != 0U)
        {
            tx_busy++;
        }
    }
    if (link_up && (tx_busy == k_tx_desc_count))
    {
        if (tx_stall_since_ == 0U)
        {
            tx_stall_since_ = now;
        }
        else if (static_cast<std::int32_t>(now - tx_stall_since_) >= static_cast<std::int32_t>(k_tx_stall_ms))
        {
            return HealthInfo{HealthFault::TxStall, 0U};
        }
    }
    else
    {
        tx_stall_since_ = 0U;
    }

    if (rx_progress_ != rx_progress_last_)
    {
        rx_progress_last_ = rx_progress_;
        rx_stall_since_ = 0U;
    }
    else if (link_up && rx_rbu_irq_ && (rx_pending() == 0U))
    {
        if (rx_stall_since_ == 0U)
        {
            rx_stall_since_ = now;
        }
        else if (static_cast<std::int32_t>(now - rx_stall_since_) >= static_cast<std::int32_t>(k_rx_stall_ms))
        {
            return HealthInfo{HealthFault::RxStall, 0U};
        }
    }
    else
    {
        rx_stall_since_ = 0U;
    }

    if (!EthPhy::instance().smi_ok())
    {
        return HealthInfo{HealthFault::Phy, 0U};
    }

    return HealthInfo{HealthFault::Ok, 0U};
}

/* ---------------------------------------------------------------------------
 * 中断服务：仅清标志，不取描述符、不调 LwIP、不打日志（docs/②架构契约/②接口契约.md §6.1）
 * ------------------------------------------------------------------------ */

void EthMac::on_isr()
{
    const std::uint32_t stat = ETH->DMASR;

    if ((stat & k_dma_flag_r) != 0U)
    {
        ETH->DMASR = k_dma_flag_r; /* 帧由任务上下文的批量取帧循环取走 */
        if (rx_ready_cb_ != nullptr)
        {
            rx_ready_cb_(rx_ready_ctx_); /* ISR 上下文：只允许投事件 */
        }
    }
    if ((stat & k_dma_flag_t) != 0U)
    {
        ETH->DMASR = k_dma_flag_t;
    }
    if ((stat & k_dma_flag_ais) != 0U)
    {
        if ((stat & k_dma_flag_rbu) != 0U)
        {
            rx_rbu_irq_ = true;
            ETH->DMASR = k_dma_flag_rbu;
        }
        if ((stat & k_dmasr_fbes) != 0U)
        {
            dma_fatal_ = true;
            ETH->DMASR = k_dmasr_fbes;
        }
        if ((stat & k_dmasr_ebs) != 0U)
        {
            dma_fatal_ = true;
            ETH->DMASR = k_dmasr_ebs;
        }
        ETH->DMASR = k_dma_flag_ais;
    }
    if ((stat & k_dma_flag_nis) != 0U)
    {
        ETH->DMASR = k_dma_flag_nis;
    }
}

} // namespace hal

/* 中断服务强符号（覆盖 startup_ch32v407.c 的 weak Default_Handler 别名）。
   必须带 interrupt("WCH-Interrupt-fast")：PFIC 以 VTF 跳转方式进入（不写 ra），
   该属性让编译器以 mret 结尾并保存恢复上下文，与 WCH EVT ch32v4x7_it.c 一致。 */
extern "C" void ETH_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
extern "C" void ETH_WKUP_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

extern "C" void ETH_IRQHandler(void)
{
    hal::EthMac::on_isr();
}

extern "C" void ETH_WKUP_IRQHandler(void)
{
    /* 唤醒中断不启用，空实现覆盖 weak Default_Handler */
}

/* ---- C 桥（lwIP 适配层用，见 hal_eth_mac.hpp 尾部声明） ----
   有意保留 std::int32_t 字节数语义（err_t 冲突边界）：错误码 <0 原样返回，
   成功返回帧长。 */
extern "C" std::int32_t eth_mac_receive_c(void *buf, std::uint16_t *len)
{
    std::uint16_t out = 0U;
    const err_t err = hal::EthMac::instance().receive(buf, out);

    if (err != ERR_OK)
    {
        return static_cast<std::int32_t>(err);
    }
    if (len != nullptr)
    {
        *len = out;
    }
    return static_cast<std::int32_t>(out);
}

extern "C" std::int32_t eth_mac_transmit_c(const void *buf, std::uint16_t len)
{
    return static_cast<std::int32_t>(hal::EthMac::instance().transmit(buf, len));
}

extern "C" std::uint32_t eth_mac_rx_pending_c(void)
{
    return hal::EthMac::instance().rx_pending();
}
