/**
 * @file    iap_command.cpp
 * @brief   iap 命令对象注册表实现；契约见 iap_command.hpp
 *
 * M9-b（2026-12-05）：裁决 #27 落地。Command 对象 execute 转发 Session 的
 * 公开 exec_cmd（Session 加一个 public 处理入口，处理器表机制不变——命令
 * 语义仍由 Session 处理器实现，Command 层提供可单测/可审计的访问面）。
 */

#include "iap_command.hpp"

#include "iap_session.hpp"

namespace iap {
namespace {

const char *k_names[8] = {"?", "report_ip", "set_ip", "report_status", "upgrade", "upgrade_ack", "reboot_req", "reboot"};

class CommandImpl final : public Command {
public:
    explicit CommandImpl(std::uint8_t code) : code_(code)
    {
    }

    err_t execute(Session &s) override
    {
        return s.exec_cmd(code_);
    }

    const char *name() const override
    {
        return k_names[code_ & 0x7U];
    }

    std::uint8_t code() const override
    {
        return code_;
    }

private:
    std::uint8_t code_;
};

CommandImpl s_cmd_01{0x01U};
CommandImpl s_cmd_02{0x02U};
CommandImpl s_cmd_03{0x03U};
CommandImpl s_cmd_04{0x04U};
CommandImpl s_cmd_05{0x05U};
CommandImpl s_cmd_06{0x06U};
CommandImpl s_cmd_07{0x07U};

const Command *s_registry[8] = {
    nullptr, &s_cmd_01, &s_cmd_02, &s_cmd_03, &s_cmd_04, &s_cmd_05, &s_cmd_06, &s_cmd_07,
};

} // namespace

const Command *command(std::uint8_t cmd)
{
    if (cmd > 0x07U) {
        return nullptr;
    }
    return s_registry[cmd];
}

} // namespace iap
