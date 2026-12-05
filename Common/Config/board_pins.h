/**
 * @file    board_pins.h
 * @brief   板级引脚映射：日志口、调试口、板载指示与配置输入
 *
 * 契约（改错静默致现场故障）：① 端口编号 0=A..4=E，必须与 pl_port_t 一致；
 * ② 11 个悬空脚不得配置为输出；③ PA13/PA14 是 SWD，不做 GPIO 重配。
 * 依据 11-09 网表（docs/①硬件/①主控板硬件详情.md 文首口径）；详见 docs/②架构契约/②接口契约.md §3.1、docs/①硬件/①主控板硬件详情.md §4
 */

#pragma once

/* 端口编号；与 Platform/Inc/hal_gpio.hpp 的 Gpio<Port, Pin> 模板参数取值一一对应 */
#define BOARD_PORT_A (0U)
#define BOARD_PORT_B (1U)
#define BOARD_PORT_C (2U)
#define BOARD_PORT_D (3U)
#define BOARD_PORT_E (4U)

/* CN1 12 路 DI（低有效；逻辑通道 1..12 → MCU 脚，docs/①硬件/①主控板硬件详情.md §7.1） */
#define BOARD_DI_PORT(ch) ((ch) == 1U ? BOARD_PORT_A : ((ch) <= 4U ? BOARD_PORT_C : BOARD_PORT_D))
#define BOARD_DI_PIN(ch) ((ch) == 1U ? 15U : ((ch) == 2U ? 10U : ((ch) == 3U ? 11U : ((ch) == 4U ? 12U : ((ch) - 5U)))))

/* CN3 12 路 DO（高有效；10k 下拉端接，docs/①硬件/①主控板硬件详情.md §7.3） */
#define BOARD_DO_PORT(ch)                                                                                   \
    ((ch) == 6U                                                                                             \
         ? BOARD_PORT_D                                                                                     \
         : ((ch) == 7U                                                                                      \
                ? BOARD_PORT_D                                                                              \
                : ((ch) == 5U                                                                               \
                       ? BOARD_PORT_D                                                                       \
                       : ((ch) == 8U                                                                        \
                              ? BOARD_PORT_C                                                                \
                              : ((ch) == 4U                                                                 \
                                     ? BOARD_PORT_D                                                         \
                                     : ((ch) == 9U                                                          \
                                            ? BOARD_PORT_C                                                  \
                                            : ((ch) == 3U                                                   \
                                                   ? BOARD_PORT_D                                           \
                                                   : ((ch) == 10U                                           \
                                                          ? BOARD_PORT_C                                    \
                                                          : ((ch) == 2U ? BOARD_PORT_D                      \
                                                                        : ((ch) == 11U                      \
                                                                               ? BOARD_PORT_C               \
                                                                               : ((ch) == 1U ? BOARD_PORT_D \
                                                                                             : BOARD_PORT_A)))))))))))
#define BOARD_DO_PIN(ch)                                                             \
    ((ch) == 1U                                                                      \
         ? 9U                                                                        \
         : ((ch) == 2U                                                               \
                ? 10U                                                                \
                : ((ch) == 3U                                                        \
                       ? 11U                                                         \
                       : ((ch) == 4U                                                 \
                              ? 12U                                                  \
                              : ((ch) == 5U                                          \
                                     ? 13U                                           \
                                     : ((ch) == 6U                                   \
                                            ? 14U                                    \
                                            : ((ch) == 7U                            \
                                                   ? 15U                             \
                                                   : ((ch) == 8U                     \
                                                          ? 6U                       \
                                                          : ((ch) == 9U              \
                                                                 ? 7U                \
                                                                 : ((ch) == 10U ? 8U \
                                                                                : ((ch) == 11U ? 9U : 8U)))))))))))

/* USART1 = 日志/命令口，PA9=TX、PA10=RX，默认复用，无需重映射（11-03 网表无交叉） */
#define BOARD_USART1_TX_PORT BOARD_PORT_A
#define BOARD_USART1_TX_PIN  (9U)
#define BOARD_USART1_RX_PORT BOARD_PORT_A
#define BOARD_USART1_RX_PIN  (10U)

/* 其余三路串口，本阶段只登记，不初始化 */
#define BOARD_USART3_TX_PORT BOARD_PORT_B /**< PB10 */
#define BOARD_USART3_TX_PIN  (10U)
#define BOARD_USART3_RX_PORT BOARD_PORT_B /**< PB11 */
#define BOARD_USART3_RX_PIN  (11U)
#define BOARD_USART7_TX_PORT BOARD_PORT_A /**< PA6，需 AFIO 重映射 01b */
#define BOARD_USART7_TX_PIN  (6U)
#define BOARD_USART7_RX_PORT BOARD_PORT_A /**< PA7，需 AFIO 重映射 01b */
#define BOARD_USART7_RX_PIN  (7U)
#define BOARD_USART8_TX_PORT BOARD_PORT_C /**< PC4 */
#define BOARD_USART8_TX_PIN  (4U)
#define BOARD_USART8_RX_PORT BOARD_PORT_C /**< PC5 */
#define BOARD_USART8_RX_PIN  (5U)
#define BOARD_USART8_DE_PORT BOARD_PORT_E /**< PE7，高=发送 */
#define BOARD_USART8_DE_PIN  (7U)

/* 板载指示与配置输入（11-09 网表口径，docs/①硬件/①主控板硬件详情.md 文首） */
#define BOARD_LED_RUN_PORT  BOARD_PORT_E /**< LED_RUN=U2.98=PE1，红，经 R44 470Ω */
#define BOARD_LED_RUN_PIN   (1U)
#define BOARD_LED_STAT_PORT BOARD_PORT_E /**< LED_STAT=U2.97=PE0，蓝，经 R43 47Ω */
#define BOARD_LED_STAT_PIN  (0U)
#define BOARD_DIP_PORT      BOARD_PORT_E /**< PE5..PE2 = SWITCH1..4，ON=低 */
#define BOARD_DIP_PIN_BASE  (2U)
#define BOARD_DIP_COUNT     (4U)
#define BOARD_TESTKEY1_PORT BOARD_PORT_E /**< TESTKEY1=PE6（TEST3 键） */
#define BOARD_TESTKEY1_PIN  (6U)
#define BOARD_TESTKEY2_PORT BOARD_PORT_B /**< TESTKEY2=PB9（TEST2 键） */
#define BOARD_TESTKEY2_PIN  (9U)
#define BOARD_TESTKEY3_PORT BOARD_PORT_B /**< TESTKEY3=PB8（TEST1 键） */
#define BOARD_TESTKEY3_PIN  (8U)

/* 节拍定时器实例：6 = TIM6（docs/②架构契约/②接口契约.md §1.2/§11#3） */
#define BOARD_TICK_TIMER (6U)

/*
 * 悬空脚（LQFP-100 物理脚号）：7/8/9/35/36/51/70/71/73/74/93
 * = PC13/PC14/PC15/PB0/PB1/PD8/PA11/PA12/PE10/PE11/PB7。
 * 由 pl_gpio.c 的保留表强制保持复位默认，禁止配置为输出或复用输出。
 */
#define BOARD_UNUSED_PIN_COUNT (11U)
