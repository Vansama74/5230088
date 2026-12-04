/**
 * @file    ao_base.hpp
 * @brief   App AO 公共基类：绑定 AoId 并在 dispatch 入口更新队列水位
 *
 * 契约：① AO 类必须经本基类构造，AoId 与 AoId 统计索引一致；② dispatch 只做
 * 计数下账，随后原样交给 QP::QActive::dispatch；③ 不得在基类内做业务。
 */

#pragma once

#include <cstdint>

#include "ao_events.hpp"
#include "ao_stats.hpp"
#include "qp_port.hpp"

namespace app {

class AoBase : public QP::QActive {
public:
    AoBase(QP::QStateHandler initial, ao_evt::AoId id) noexcept
        : QP::QActive(initial), id_(id)
    {
    }

    ao_evt::AoId id() const noexcept
    {
        return id_;
    }

    void dispatch(QP::QEvt const *e, std::uint_fast8_t qsId) override
    {
        ao::Stats::instance().dispatched(id_);
        QP::QActive::dispatch(e, qsId);
    }

private:
    ao_evt::AoId id_;
};

} // namespace app
