/**
 * @file    ao_base.hpp
 * @brief   App AO 公共基类（CRTP，docs/②架构契约/①架构与总规划.md §4.15.5 ⑤）
 *
 * 契约：① AO 类必须经本基类构造，AoId 与统计索引一致；② dispatch 只做计数
 * 下账后原样交给 QP::QActive::dispatch；③ start_ao（队列数组/start/统计挂钩）
 * 统一由基类模板提供（#29 ⑤）；④ 不得在基类内做业务。
 */

#pragma once

#include <cstdint>

#include "ao_events.hpp"
#include "ao_stats.hpp"
#include "qp_port.hpp"

namespace app {

/** @brief AO 公共基类（CRTP）：AoId 绑定 + dispatch 计数 + 统一 start_ao。 */
template <typename Derived, std::uint8_t QLen>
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

    /** @brief 统一启动：队列数组 + start（QK 单栈：栈参数必须为空）+ 统计挂钩。 */
    static void start_ao(QP::QPrioSpec prio)
    {
        Derived::instance().start(prio, queue_, QLen, nullptr, 0U);
        ao::Stats::instance().set_queue_len(Derived::instance().id(), QLen);
    }

private:
    static QP::QEvtPtr queue_[QLen];

    ao_evt::AoId id_;
};

template <typename Derived, std::uint8_t QLen>
QP::QEvtPtr AoBase<Derived, QLen>::queue_[QLen];

} // namespace app
