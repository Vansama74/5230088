/**
 * @file    boot_record.h
 * @brief   BOOTMETA / PARAM 双份记录的常量与二进制布局（本阶段不实现读写）
 *
 * 契约（改错静默致现场故障）：① 记录布局与 docs/②架构契约/③Flash分区与Bootloader.md §5.2、§5.3 逐字节一致；
 * ② 记录 CRC 用 crc32_words_be() 口径；
 * ③ 两份记录 A/B 轮换，禁止擦除当前活动副本。
 * 详见 docs/②架构契约/③Flash分区与Bootloader.md §5
 */

#pragma once

#include <stdint.h>

#define BOOTMETA_MAGIC     (0x544F4F42U) /**< ASCII "BOOT"，LE 字节 42 4F 4F 54 */
#define BOOTMETA_REC_VER   (1U)
#define BOOTMETA_REC_SIZE  (160U)
#define BOOTMETA_CRC_BYTES (156U) /**< CRC 覆盖 0x00..0x9B */

#define PARAM_MAGIC     (0x41524150U) /**< ASCII "PARA"，LE 字节 50 41 52 41 */
#define PARAM_REC_SIZE  (68U)
#define PARAM_CRC_BYTES (64U) /**< CRC 覆盖 0x00..0x3F */

#define BOOTMETA_SLOT_A_OFFSET (0U)
#define BOOTMETA_SLOT_B_OFFSET (4096U)
#define PARAM_SLOT_A_OFFSET    (0U)
#define PARAM_SLOT_B_OFFSET    (4096U)

/* update_sta 状态机；取值与 docs/②架构契约/③Flash分区与Bootloader.md 表 5-3 一致 */
typedef enum
{
    BOOT_STATE_IDLE = 0,
    BOOT_STATE_RECOVERY_REQ = 1,
    BOOT_STATE_DOWNLOADING = 2,
    BOOT_STATE_STAGED = 3,
    BOOT_STATE_INSTALLING = 4,
    BOOT_STATE_FAILED = 5,
    BOOT_STATE_ROLLBACK = 6
} boot_state_t;

/* flags 位；取值与 docs/②架构契约/③Flash分区与Bootloader.md 表 5-4 一致 */
#define BOOT_FLAG_GOLDEN_VALID    (1U << 0)
#define BOOT_FLAG_FORCE_RECOVERY  (1U << 1)
#define BOOT_FLAG_ROLLED_BACK     (1U << 2)
#define BOOT_FLAG_SERIAL_VALID    (1U << 3)
#define BOOT_FLAG_APP_UNCONFIRMED (1U << 4)

typedef struct __attribute__((packed))
{
    uint32_t magic;          /**< 0x00 固定 0x544F4F42 */
    uint16_t rec_ver;        /**< 0x04 记录格式版本，当前 1 */
    uint16_t rec_size;       /**< 0x06 记录字节数，当前 160 */
    uint32_t seq;            /**< 0x08 单调递增序号，按有符号差值比较 */
    uint32_t update_sta;     /**< 0x0C boot_state_t */
    uint32_t flags;          /**< 0x10 BOOT_FLAG_* 位图 */
    uint32_t app_size;       /**< 0x14 当前 App 字节数，4 的倍数 */
    uint32_t app_crc32;      /**< 0x18 App 整片 CRC32-MPEG2 */
    uint8_t app_version[32]; /**< 0x1C ASCII，NUL 填充 */
    uint32_t stg_size;       /**< 0x3C Staging 字节数，4 的倍数 */
    uint32_t stg_crc32;      /**< 0x40 Staging 整片 CRC32-MPEG2 */
    uint8_t stg_version[32]; /**< 0x44 ASCII，NUL 填充 */
    uint16_t fail_count;     /**< 0x64 连续未确认启动次数 */
    uint16_t rollback_cnt;   /**< 0x66 累计回滚次数 */
    uint32_t golden_size;    /**< 0x68 Golden 字节数，4 的倍数 */
    uint32_t golden_crc32;   /**< 0x6C Golden 整片 CRC32-MPEG2 */
    uint8_t serial[16];      /**< 0x70 ASCII，NUL 填充 */
    uint16_t layout_ver;     /**< 0x80 分区表版本，当前 1 */
    uint16_t last_error;     /**< 0x82 最近一次内部错误码 */
    uint8_t reserved[24];    /**< 0x84 保留，写 0 */
    uint32_t crc32;          /**< 0x9C 覆盖 0x00..0x9B */
} dev_bootmeta_t;

typedef struct __attribute__((packed))
{
    uint32_t magic;          /**< 0x00 固定 0x41524150 */
    uint32_t seq;            /**< 0x04 单调递增序号 */
    uint8_t ip[4];           /**< 0x08 本机 IPv4，默认 192.168.114.100 */
    uint8_t mask[4];         /**< 0x0C 子网掩码，默认 255.255.255.0 */
    uint8_t gw[4];           /**< 0x10 网关，默认 192.168.114.1 */
    uint16_t tcp_port;       /**< 0x14 业务端口，默认 9528 */
    uint16_t udp_port;       /**< 0x16 IAP UDP 端口，固定 10011 */
    uint32_t baud[3];        /**< 0x18 USART3/7/8 波特率，默认 9600 */
    uint16_t do_safe_mask;   /**< 0x24 DO 安全态位图，默认 0 */
    uint16_t di_debounce_ms; /**< 0x26 去抖窗口 10..20ms */
    uint16_t adc_zero[4];    /**< 0x28 四通道零点 */
    uint16_t adc_gain[4];    /**< 0x30 四通道增益 ×1000 */
    uint8_t mac[6];          /**< 0x38 全 0 = 由 UID 派生 */
    uint8_t pad[2];          /**< 0x3E 对齐填充，0x00 */
    uint32_t crc32;          /**< 0x40 覆盖 0x00..0x3F */
} dev_param_t;

#ifdef __cplusplus
/* POD/ABI 契约收拢（docs/③工程历史/①工程规范与构建.md §5 第 15 条、
   docs/②架构契约/②接口契约.md §0.2）：跨固件 flash 记录布局偏移断言与注释同源 */
#include <cstddef>
#include <type_traits>

static_assert(sizeof(dev_bootmeta_t) == 160, "dev_bootmeta_t layout must be 160B");
static_assert(sizeof(dev_param_t) == 68, "dev_param_t layout must be 68B");
static_assert(offsetof(dev_bootmeta_t, app_version) == 0x1C, "dev_bootmeta_t app_version offset");
static_assert(offsetof(dev_bootmeta_t, serial) == 0x70, "dev_bootmeta_t serial offset");
static_assert(offsetof(dev_bootmeta_t, crc32) == 0x9C, "dev_bootmeta_t crc32 offset");
static_assert(offsetof(dev_param_t, crc32) == 0x40, "dev_param_t crc32 offset");
static_assert(std::is_trivially_copyable<dev_bootmeta_t>::value, "dev_bootmeta_t must be trivially copyable");
static_assert(std::is_standard_layout<dev_bootmeta_t>::value, "dev_bootmeta_t must be standard layout");
static_assert(std::is_trivially_copyable<dev_param_t>::value, "dev_param_t must be trivially copyable");
static_assert(std::is_standard_layout<dev_param_t>::value, "dev_param_t must be standard layout");
#endif
