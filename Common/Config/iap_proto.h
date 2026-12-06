/**
 * @file    iap_proto.h
 * @brief   0E 远程升级协议与 .ota 包头常量（本阶段只落常量，不实现协议）
 *
 * 契约（改错静默致现场故障）：① 帧头、命令码、长度上限与 docs/②架构契约/④远程升级协议.md 一致；
 * ② CRC 一律用 crc32_words_be()，按 word MSB-first 喂数；
 * ③ 命令码高 16 位区分方向，应答固定 0xB4xx。
 * 详见 docs/②架构契约/④远程升级协议.md §3、§4、§7；docs/②架构契约/③Flash分区与Bootloader.md §10.2
 */

#pragma once

#define IAP_FRAME_HEAD        (0x5A5A5A5AU) /**< 帧头，线上 LE 字节 5A 5A 5A 5A */
#define IAP_FRAME_HDR_WORDS   (4U)          /**< head/seq/cmd/len */
#define IAP_FRAME_CRC_WORDS   (1U)
#define IAP_FRAME_MAX_PAYLOAD (256U)  /**< len 上限，word 数 */
#define IAP_FRAME_MIN_BYTES   (20U)   /**< len=0 时总长 */
#define IAP_FRAME_MAX_BYTES   (1044U) /**< len=256 时总长 */

#define IAP_CMD_REQ_BASE       (0x00004B00U) /**< 上位机 → 下位机 */
#define IAP_CMD_ACK_BASE       (0x0000B400U) /**< 下位机 → 上位机 */
#define IAP_CMD_REPORT_IP      (0x01U)
#define IAP_CMD_SET_IP         (0x02U)
#define IAP_CMD_REPORT_STATUS  (0x03U)
#define IAP_CMD_PREPARE        (0x04U)
#define IAP_CMD_TRANSFER       (0x05U)
#define IAP_CMD_ENTER_RECOVERY (0x06U)
#define IAP_CMD_REBOOT         (0x07U)

/* 内部错误码（docs/②架构契约/④远程升级协议.md §9.2，只落 BOOTMETA.last_error / USART1 日志，不上线）。
   单一来源：会话层与角色层直接引用，禁止本地复刻。 */
#define IAP_ERR_POWER_LOSS  (0x0100U) /**< 升级中掉电；由状态机恢复 */
#define IAP_ERR_CFG_CRC     (0x0101U) /**< BOOTMETA/PARAM 两份均无效 */
#define IAP_ERR_APP_CRC     (0x0102U) /**< App 整片 CRC 不符 */
#define IAP_ERR_STG_CRC     (0x0103U) /**< Staging 整片 CRC 不符 */
#define IAP_ERR_GOLDEN_CRC  (0x0104U) /**< Golden 校验失败 */
#define IAP_ERR_JUMP        (0x0105U) /**< 跳转前置检查失败 */
#define IAP_ERR_IWDG        (0x0106U) /**< 未确认启动期间看门狗复位 */
#define IAP_ERR_UNSUPPORTED (0x0107U) /**< 命令码不支持 */
#define IAP_ERR_TIMEOUT     (0x0108U) /**< 会话/等待超时 */
#define IAP_ERR_ROLLBACK    (0x0109U) /**< 已执行 Golden 回滚 */
#define IAP_ERR_PARAM       (0x010AU) /**< 0x02 端口高 16 位非 0 等参数错误 */
#define IAP_ERR_FLASH       (0x010BU) /**< Flash 擦写失败（安装/回滚期间） */

#define IAP_UDP_PORT   (10011U)  /**< 出厂默认 IAP 端口 */
#define IAP_USART_BAUD (115200U) /**< USART1 救援口，8N1 */

/* .ota 上位机打包头，不写入 App 区 */
#define OTA_HDR_MAGIC      "OTA5" /**< 4 字节 ASCII */
#define OTA_HDR_VERSION    (1U)
#define OTA_HDR_SIZE       (32U)
#define OTA_LAYOUT_VER     (1U)
#define OTA_IMAGE_MAX_SIZE (256U * 1024U)

/* 帧尺寸对偶断言（契约 §0.10 #5，M13 ④ 补齐）：各常量互为推导，任一改动在此拦截 */
#if defined(__cplusplus)
static_assert(IAP_FRAME_MIN_BYTES == (IAP_FRAME_HDR_WORDS + IAP_FRAME_CRC_WORDS) * 4U, "IAP_FRAME_MIN_BYTES");
static_assert(IAP_FRAME_MAX_BYTES == (IAP_FRAME_HDR_WORDS + IAP_FRAME_MAX_PAYLOAD + IAP_FRAME_CRC_WORDS) * 4U,
              "IAP_FRAME_MAX_BYTES");
#endif
