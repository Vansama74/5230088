/**
 * @file    board_pins.h
 * @brief   板级引脚映射：日志口、调试口、板载指示与配置输入
 *
 * 契约（改错静默致现场故障）：① 端口编号 0=A..4=E，必须与 pl_port_t 一致；
 * ② 12 个悬空脚不得配置为输出；③ PA13/PA14 是 SWD，不做 GPIO 重配。
 * 详见 docs/02_HAL_BSP接口设计.md §3.1、docs/00_主控板硬件详情.md §4
 */

#pragma once

/* 端口编号；与 Platform/Inc/pl_gpio.h 的 pl_port_t 取值一一对应 */
#define BOARD_PORT_A            (0U)
#define BOARD_PORT_B            (1U)
#define BOARD_PORT_C            (2U)
#define BOARD_PORT_D            (3U)
#define BOARD_PORT_E            (4U)

/* USART1 = 日志/命令口，PA9=TX、PA10=RX，默认复用，无需重映射 */
#define BOARD_USART1_TX_PORT    BOARD_PORT_A
#define BOARD_USART1_TX_PIN     (9U)
#define BOARD_USART1_RX_PORT    BOARD_PORT_A
#define BOARD_USART1_RX_PIN     (10U)

/* 其余三路串口，本阶段只登记，不初始化 */
#define BOARD_USART3_TX_PORT    BOARD_PORT_B   /**< PB10 */
#define BOARD_USART3_TX_PIN     (10U)
#define BOARD_USART3_RX_PORT    BOARD_PORT_B   /**< PB11 */
#define BOARD_USART3_RX_PIN     (11U)
#define BOARD_USART7_TX_PORT    BOARD_PORT_A   /**< PA6，需 AFIO 重映射 01b */
#define BOARD_USART7_TX_PIN     (6U)
#define BOARD_USART7_RX_PORT    BOARD_PORT_A   /**< PA7，需 AFIO 重映射 01b */
#define BOARD_USART7_RX_PIN     (7U)
#define BOARD_USART8_TX_PORT    BOARD_PORT_C   /**< PC4 */
#define BOARD_USART8_TX_PIN     (4U)
#define BOARD_USART8_RX_PORT    BOARD_PORT_C   /**< PC5 */
#define BOARD_USART8_RX_PIN     (5U)
#define BOARD_USART8_DE_PORT    BOARD_PORT_E   /**< PE7，高=发送 */
#define BOARD_USART8_DE_PIN     (7U)

/* 板载指示与配置输入 */
#define BOARD_LED_RUN_PORT      BOARD_PORT_E   /**< PE0，高电平点亮 */
#define BOARD_LED_RUN_PIN       (0U)
#define BOARD_DIP_PORT          BOARD_PORT_E   /**< PE5..PE2 = SWITCH1..4，ON=低 */
#define BOARD_DIP_PIN_BASE      (2U)
#define BOARD_DIP_COUNT         (4U)
#define BOARD_KEY1_PORT         BOARD_PORT_E   /**< PE6 */
#define BOARD_KEY1_PIN          (6U)
#define BOARD_KEY2_PORT         BOARD_PORT_B   /**< PB8 */
#define BOARD_KEY2_PIN          (8U)
#define BOARD_KEY3_PORT         BOARD_PORT_B   /**< PB9 */
#define BOARD_KEY3_PIN          (9U)

/*
 * 悬空脚（LQFP-100 物理脚号）：7/8/9/35/36/51/70/71/73/74/93/98
 * = PC13/PC14/PC15/PB0/PB1/PD8/PA11/PA12/PE10/PE11/PB7/PE1。
 * 由 pl_gpio.c 的保留表强制保持复位默认，禁止配置为输出或复用输出。
 */
#define BOARD_UNUSED_PIN_COUNT  (12U)
