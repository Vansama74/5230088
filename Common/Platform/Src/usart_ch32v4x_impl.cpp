/**
 * @file    usart_ch32v4x_impl.cpp
 * @brief   IUsart 的 ch32v4x 实现：转发 hal::Usart 类（chip access 集中此处）
 *
 * M9-b（2026-12-05）：ChipBackend 接口 + impl（裁决 #25）首件落地。hal::Usart
 * 已含全部 chip access（收敛在 usart 实现内），本 impl 为接口适配层——换芯片
 * 时重写本文件（与 hal::Usart 的芯片访问区），IUsart 接口与上层零改动。
 */

#include "iusart.hpp"

#include "hal_usart.hpp"

namespace hal {
namespace {

class UsartCh32v4xImpl final : public IUsart {
public:
    explicit UsartCh32v4xImpl(std::uint8_t n) : n_(n)
    {
    }

    err_t write(const void *buf, std::uint32_t len) override
    {
        switch (n_) {
            case 1U:
                return Usart<1U>::instance().write(buf, len);
            case 3U:
                return Usart<3U>::instance().write(buf, len);
            case 7U:
                return Usart<7U>::instance().write(buf, len);
            default:
                return Usart<8U>::instance().write(buf, len);
        }
    }

    std::int32_t read(void *buf, std::uint32_t len) override
    {
        switch (n_) {
            case 1U:
                return Usart<1U>::instance().read(buf, len);
            case 3U:
                return Usart<3U>::instance().read(buf, len);
            case 7U:
                return Usart<7U>::instance().read(buf, len);
            default:
                return Usart<8U>::instance().read(buf, len);
        }
    }

    std::uint32_t tx_free() const override
    {
        switch (n_) {
            case 1U:
                return Usart<1U>::instance().tx_free();
            case 3U:
                return Usart<3U>::instance().tx_free();
            case 7U:
                return Usart<7U>::instance().tx_free();
            default:
                return Usart<8U>::instance().tx_free();
        }
    }

    std::uint32_t rx_available() const override
    {
        switch (n_) {
            case 1U:
                return Usart<1U>::instance().rx_available();
            case 3U:
                return Usart<3U>::instance().rx_available();
            case 7U:
                return Usart<7U>::instance().rx_available();
            default:
                return Usart<8U>::instance().rx_available();
        }
    }

private:
    std::uint8_t n_;
};

UsartCh32v4xImpl s_usart1{1U};
UsartCh32v4xImpl s_usart3{3U};
UsartCh32v4xImpl s_usart7{7U};
UsartCh32v4xImpl s_usart8{8U};

} // namespace

IUsart &usart(std::uint8_t n)
{
    switch (n) {
        case 1U:
            return s_usart1;
        case 3U:
            return s_usart3;
        case 7U:
            return s_usart7;
        default:
            return s_usart8;
    }
}

} // namespace hal
