/**
 * @file    startup_ch32v407.c
 * @brief   C 向量表与复位入口：置 gp/sp、初始化 .data/.bss、调用 SystemInit/main
 *
 * 契约（改错静默致现场故障）：① 向量表顺序必须与 WCH EVT V1.0.0 一致，不得增删；
 * ② _start 位于镜像首地址且为 4 字节跳转指令；③ mtvec = _start | 3（绝对地址表）；
 * ④ 不得在 .data/.bss 初始化前调用任何 C 代码；
 * ⑤ 所有中断服务函数（含 Default_Handler 及各模块强符号 ISR）必须带
 *    __attribute__((interrupt("WCH-Interrupt-fast")))——PFIC 以跳转方式进入 ISR
 *    不写 ra，该属性让编译器以 mret 收尾（与 WCH EVT ch32v4x7_it.c 一致）。
 * 详见 docs/③工程历史/①工程规范与构建.md（附录卷 II） §4、docs/②架构契约/③Flash分区与Bootloader.md §6.4
 */

#include <stdint.h>

#include "ch32v4x7.h"
#include "core_clk.h"

typedef void (*vector_fn_t)(void);

extern uint32_t _sidata[];
extern uint32_t _sdata[];
extern uint32_t _edata[];
extern uint32_t _sbss[];
extern uint32_t _ebss[];
/* newlib 静态构造遍历：调用链接脚本 .preinit_array/.init_array 中的所有函数。
   QP 的 AO 静态实例依赖构造函数（docs/②架构契约/①架构与总规划.md §4.13（原 docs/09 §6.3），必须在此调用。 */
extern void __libc_init_array(void);

void Default_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void Reset_Handler(void);
void SystemInit(void);
int main(void);

void NMI_Handler(void) __attribute__((weak, alias("Default_Handler")));
void HardFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void Ecall_M_Mode_Handler(void) __attribute__((weak, alias("Default_Handler")));
void Ecall_U_Mode_Handler(void) __attribute__((weak, alias("Default_Handler")));
void Break_Point_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SysTick_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SW_Handler(void) __attribute__((weak, alias("Default_Handler")));
void WWDG_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void PVD_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TAMPER_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void RTC_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void FLASH_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void RCC_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI0_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI4_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel4_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel5_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel6_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel7_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void ADC1_2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void CAN1_TX_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void CAN1_RX0_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void CAN1_RX1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void CAN1_SCE_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI9_5_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM1_BRK_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM1_UP_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM1_TRG_COM_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM1_CC_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM4_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void I2C1_EV_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void I2C1_ER_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void I3C_EV_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void I3C_ER_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void SPI1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void SPI2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI15_10_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void RTCAlarm_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USBHS2WakeUp_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM8_BRK_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM8_UP_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM8_TRG_COM_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM8_CC_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void RNG_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void SDIO_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM5_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void SPI3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART4_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART5_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM6_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM7_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel4_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel5_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void ETH_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void ETH_WKUP_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void LTDC_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void PSRAM_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART9_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART10_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USBHS1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USBHS1Wakeup_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USBHS2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DVP_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART6_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART7_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART8_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel8_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel9_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel10_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel11_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel12_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel13_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void I3CWakeup_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void ARGB_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel6_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel7_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel8_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel9_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel10_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA2_Channel11_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));

/*
 * 复位入口：_start 占镜像首 4 字节，随后紧跟中断向量表。
 * CSR 初值取自 WCH EVT startup_ch32v4x7.S：0xBC0 预取=0x21（最先开启：180MHz 硬件兜底态下跳转进入时取指依赖预取，板上实证）；0x805 清 INTC bit8；
 * 0xBC1 嵌套级=1；0x804=0x7 开嵌套与硬件堆栈；mstatus=0x688 置 FS/MIE/MPIE。
 */
__asm__(".section .init,\"ax\",@progbits\n"
        ".globl _start\n"
        ".align 1\n"
        "_start:\n"
        "    .option push\n"
        "    .option norvc\n"
        "    j    reset_entry\n"
        "    .option pop\n"
        ".section .text.reset_entry,\"ax\",@progbits\n"
        "reset_entry:\n"
        "    li   t0, 0x21\n"
        "    csrw 0xBC0, t0\n"
        "    .option push\n"
        "    .option norelax\n"
        "    la   gp, __global_pointer$\n"
        "    .option pop\n"
        "    la   sp, _eusrstack\n"
        "    li   t0, 0x100\n"
        "    csrc 0x805, t0\n"
        "    li   t0, 0x01\n"
        "    csrw 0xBC1, t0\n"
        "    li   t0, 0x07\n"
        "    csrw 0x804, t0\n"
        "    la   t0, _start\n"
        "    ori  t0, t0, 3\n"
        "    csrw mtvec, t0\n"
        /* MIE 延后到 Reset_Handler 完成 .data/.bss 初始化之后再开（0x680 = 0x688
       去掉 MIE 位）：Boot 遗留的 PFIC 挂起中断若在此处立即进入，ISR 会读
       未初始化的 .bss 回调表 → 跳飞 → 反复重启（板上实证）。
       配套修复：Boot 跳转（hal::ClockTree::jump）前清 PFIC IENR/IPRR。 */
        "    li   t0, 0x680\n"
        "    csrw mstatus, t0\n"
        "    j    Reset_Handler\n");

void Default_Handler(void)
{
    for (;;)
    {
    }
}

void Reset_Handler(void)
{
    uint32_t *src = _sidata;
    uint32_t *dst = _sdata;
    while (dst < _edata)
    {
        *dst = *src;
        dst++;
        src++;
    }

    for (dst = _sbss; dst < _ebss; dst++)
    {
        *dst = 0U;
    }

    /* C++ 全局/静态对象构造（QP AO 静态实例）：必须在 .data/.bss 就绪之后、
       任何依赖构造完成的代码之前执行 */
    __libc_init_array();

    /* .data/.bss/构造全部就绪，安全开中断（reset_entry 里只置了 0x680） */
    __asm__ volatile("csrs mstatus, 8" : : : "memory");

    SystemInit();
    (void)main();
    for (;;)
    {
    }
}

/* 向量表紧随 .init 的 _start 4 字节跳转之后（_start 占偏移 0）。
 * 布局与 WCH EVT startup_ch32v4x7.S 一致：0x04 为保留 0，0x08 起 NMI_Handler，
 * 此后按中断号顺序。缺 0x04 保留项会导致全部外设中断向量错位 4 字节
 * （如 TIM6 中断会跳进 TIM7 槽）。 */
__attribute__((used, section(".vector"))) const vector_fn_t g_vector_table[] = {
    (vector_fn_t)0, /* EVT 布局 0x04 处保留 0（EVT .word 0，本工程原先缺此项） */
    NMI_Handler,
    HardFault_Handler,
    (vector_fn_t)0,
    Ecall_M_Mode_Handler,
    (vector_fn_t)0,
    (vector_fn_t)0,
    Ecall_U_Mode_Handler,
    Break_Point_Handler,
    (vector_fn_t)0,
    (vector_fn_t)0,
    SysTick_Handler,
    (vector_fn_t)0,
    SW_Handler,
    (vector_fn_t)0,
    WWDG_IRQHandler,
    PVD_IRQHandler,
    TAMPER_IRQHandler,
    RTC_IRQHandler,
    FLASH_IRQHandler,
    RCC_IRQHandler,
    EXTI0_IRQHandler,
    EXTI1_IRQHandler,
    EXTI2_IRQHandler,
    EXTI3_IRQHandler,
    EXTI4_IRQHandler,
    DMA1_Channel1_IRQHandler,
    DMA1_Channel2_IRQHandler,
    DMA1_Channel3_IRQHandler,
    DMA1_Channel4_IRQHandler,
    DMA1_Channel5_IRQHandler,
    DMA1_Channel6_IRQHandler,
    DMA1_Channel7_IRQHandler,
    ADC1_2_IRQHandler,
    CAN1_TX_IRQHandler,
    CAN1_RX0_IRQHandler,
    CAN1_RX1_IRQHandler,
    CAN1_SCE_IRQHandler,
    EXTI9_5_IRQHandler,
    TIM1_BRK_IRQHandler,
    TIM1_UP_IRQHandler,
    TIM1_TRG_COM_IRQHandler,
    TIM1_CC_IRQHandler,
    TIM2_IRQHandler,
    TIM3_IRQHandler,
    TIM4_IRQHandler,
    I2C1_EV_IRQHandler,
    I2C1_ER_IRQHandler,
    I3C_EV_IRQHandler,
    I3C_ER_IRQHandler,
    SPI1_IRQHandler,
    SPI2_IRQHandler,
    USART1_IRQHandler,
    USART2_IRQHandler,
    USART3_IRQHandler,
    EXTI15_10_IRQHandler,
    RTCAlarm_IRQHandler,
    USBHS2WakeUp_IRQHandler,
    TIM8_BRK_IRQHandler,
    TIM8_UP_IRQHandler,
    TIM8_TRG_COM_IRQHandler,
    TIM8_CC_IRQHandler,
    RNG_IRQHandler,
    (vector_fn_t)0,
    SDIO_IRQHandler,
    TIM5_IRQHandler,
    SPI3_IRQHandler,
    USART4_IRQHandler,
    USART5_IRQHandler,
    TIM6_IRQHandler,
    TIM7_IRQHandler,
    DMA2_Channel1_IRQHandler,
    DMA2_Channel2_IRQHandler,
    DMA2_Channel3_IRQHandler,
    DMA2_Channel4_IRQHandler,
    DMA2_Channel5_IRQHandler,
    ETH_IRQHandler,
    ETH_WKUP_IRQHandler,
    LTDC_IRQHandler,
    PSRAM_IRQHandler,
    USART9_IRQHandler,
    USART10_IRQHandler,
    USBHS1_IRQHandler,
    USBHS1Wakeup_IRQHandler,
    USBHS2_IRQHandler,
    DVP_IRQHandler,
    USART6_IRQHandler,
    USART7_IRQHandler,
    USART8_IRQHandler,
    DMA1_Channel8_IRQHandler,
    DMA1_Channel9_IRQHandler,
    DMA1_Channel10_IRQHandler,
    DMA1_Channel11_IRQHandler,
    DMA1_Channel12_IRQHandler,
    DMA1_Channel13_IRQHandler,
    I3CWakeup_IRQHandler,
    ARGB_IRQHandler,
    DMA2_Channel6_IRQHandler,
    DMA2_Channel7_IRQHandler,
    DMA2_Channel8_IRQHandler,
    DMA2_Channel9_IRQHandler,
    DMA2_Channel10_IRQHandler,
    DMA2_Channel11_IRQHandler,
};
