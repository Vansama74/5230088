/**
 * @file    hal_log.hpp
 * @brief   分级日志类：级别裁剪、单条 ≤96 字节、通道按 PL_LOG_SINK 切换
 *
 * 契约（改错静默致现场故障）：① 通道满时丢弃整条并累加 dropped，不阻塞；
 * ② 只支持 %d %u %x %s %c，不支持浮点；③ ISR 内不得调用 write()，只用 isr()；
 * ④ 本模块不得在 uart / flash 临界区内调用。
 * 详见 docs/②架构契约/②接口契约.md §9.1、docs/③工程历史/①工程规范与构建.md §7
 */

#pragma once

#include <cstdint>

namespace hal {

/** @brief 分级日志后端（UART/RTT 按 PL_LOG_SINK 编译期选择）。 */
class Log final {
public:
    /** @brief 日志级别；数值与历史 PL_LOG_* 枚举一致（0..4）。 */
    enum class Level : std::uint8_t {
        None = 0, /**< 关闭 */
        Err = 1,  /**< 硬件错误、校验失败、状态机非法 */
        Warn = 2, /**< 重试、降级、链路断开 */
        Info = 3, /**< 启动、版本、链路建立、升级阶段 */
        Dbg = 4   /**< 调试细节 */
    };

    static constexpr std::uint32_t k_buf_size = 96U; /**< 单条格式化缓冲，含结尾 NUL */

    /** @brief hw_dev initcall：按 PL_LOG_SINK 确保 uart/rtt 已初始化；幂等。 */
    static void init();

    /**
     * @brief  输出一条分级日志（任务上下文）。
     * @param  lvl  级别；高于编译期 PL_LOG_LEVEL 时直接返回。
     * @param  tag  模块标签，≤8 字符，小写。
     * @param  fmt  格式串，只支持 %d %u %x %s %c。
     * @note   非阻塞；通道无空间时整条丢弃。
     */
    static void write(Level lvl, const char *tag, const char *fmt, ...)
        __attribute__((format(printf, 3, 4)));

    /**
     * @brief  ISR 专用事件日志：sink 含 RTT 时直写 RTT，含 UART 时入环待 poll 输出。
     * @param  tag_id  模块编号 0..255，输出为两位十六进制。
     * @param  v1      事件参数 1。
     * @param  v2      事件参数 2。
     * @note   无 printf 格式化；每次中断最多 1 条。禁止在 write() 临界区内调用。
     */
    static void isr(std::uint8_t tag_id, std::uint32_t v1, std::uint32_t v2);

    /** @brief 主循环调用：出环把 ISR 事件经 UART 通道输出；sink 不含 UART 时为空操作。 */
    static void poll();

    /** @brief 设置运行期级别；高于该级别的日志被丢弃。 */
    static void set_level(Level lvl);

    /** @brief 返回运行期级别。 */
    static Level level();

    /** @brief 返回因通道满或级别过滤而丢弃的条数。 */
    static std::uint32_t dropped();
};

} // namespace hal
