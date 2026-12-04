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

#define IAP_FRAME_HEAD          (0x5A5A5A5AU)   /**< 帧头，线上 LE 字节 5A 5A 5A 5A */
#define IAP_FRAME_HDR_WORDS     (4U)            /**< head/seq/cmd/len */
#define IAP_FRAME_CRC_WORDS     (1U)
#define IAP_FRAME_MAX_PAYLOAD   (256U)          /**< len 上限，word 数 */
#define IAP_FRAME_MIN_BYTES     (20U)           /**< len=0 时总长 */
#define IAP_FRAME_MAX_BYTES     (1044U)         /**< len=256 时总长 */

#define IAP_CMD_REQ_BASE        (0x00004B00U)   /**< 上位机 → 下位机 */
#define IAP_CMD_ACK_BASE        (0x0000B400U)   /**< 下位机 → 上位机 */
#define IAP_CMD_REPORT_IP       (0x01U)
#define IAP_CMD_SET_IP          (0x02U)
#define IAP_CMD_REPORT_STATUS   (0x03U)
#define IAP_CMD_PREPARE         (0x04U)
#define IAP_CMD_TRANSFER        (0x05U)
#define IAP_CMD_ENTER_RECOVERY  (0x06U)
#define IAP_CMD_REBOOT          (0x07U)

#define IAP_UDP_PORT            (10011U)        /**< 出厂默认 IAP 端口 */
#define IAP_USART_BAUD          (115200U)       /**< USART1 救援口，8N1 */

/* .ota 上位机打包头，不写入 App 区 */
#define OTA_HDR_MAGIC           "OTA5"          /**< 4 字节 ASCII */
#define OTA_HDR_VERSION         (1U)
#define OTA_HDR_SIZE            (32U)
#define OTA_LAYOUT_VER          (1U)
#define OTA_IMAGE_MAX_SIZE      (256U * 1024U)
