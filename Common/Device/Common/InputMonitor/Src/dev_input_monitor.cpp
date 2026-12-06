/**
 * @file    dev_input_monitor.cpp
 * @brief   dev::InputMonitor 实现：DI 轮询 + 事件投递；契约见 dev_input_monitor.hpp
 *
 * M9-b：docs/②架构契约/①架构与总规划.md §4.10 落地。
 * 与 QP 解耦（#15）：App 侧 sink 投 Supervisor（登记未路由事件计数转 Diag 观测），
 * 协议到后 sink 改投业务 AO，通道层不动。
 */

#include "dev_input_monitor.hpp"

#include "dev_di.hpp"

namespace dev
{

InputMonitor &InputMonitor::instance()
{
    static InputMonitor inst;
    return inst;
}

void InputMonitor::subscribe(EventSink sink, void *ctx)
{
    for (std::uint8_t i = 0U; i < k_max_subscribers; i++)
    {
        if (subs_[i].sink == nullptr)
        {
            subs_[i].sink = sink;
            subs_[i].ctx = ctx;
            break;
        }
    }
    last_state_ = Di::instance().state();
    inited_ = true;
}

void InputMonitor::poll()
{
    if (!inited_)
    {
        return;
    }

    Di::instance().poll();
    const std::uint16_t changed = Di::instance().changed();

    if (changed != 0U)
    {
        /* 只通知「有事实」：载荷（app::EvtDiChange）由 App 侧桥接在 RTC 内
           从 dev::Di 读取后构造（docs/②架构契约/②接口契约.md §5.4 ⑤ 收口） */
        for (std::uint8_t i = 0U; i < k_max_subscribers; i++)
        {
            if (subs_[i].sink != nullptr)
            {
                subs_[i].sink(subs_[i].ctx);
            }
        }
    }
    last_state_ = Di::instance().state();
}

} // namespace dev
