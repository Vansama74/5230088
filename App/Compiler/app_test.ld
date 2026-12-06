/*
 * app_test.ld：app 独立测试版链接脚本（仅测试用，不入正式发布）
 *
 * 由 Compiler/app.ld 原样复制，唯一改动：APP 区 ORIGIN 0x00034000 → 0x00000000，
 * 使 .text 首部（.init 的 _start 4 字节跳转 + .vector 向量表）落在上电复位向量处，
 * 无需 Bootloader 即可直接运行。其余 MEMORY 区与 RAM/栈定义完全不变。
 * 架构：全表 0x00000000 系（Code Flash 主映射），与 WCH EVT 一致；
 * 0x08000000 系为 alias region，禁止链接。正式发布仍使用 app.ld
 * （0x00034000 布局，由 Bootloader 跳转），本文件不改 flash_map.h。
 */
ENTRY(_start)
/* ------ RTT begin: 强制保留 PROVIDE 符号（OpenOCD rtt setup 从 map 取 _pl_rtt_cb） ------ */
EXTERN(_pl_rtt_cb)
/* ------ RTT end ------ */
MEMORY
{
    BOOT (rx) : ORIGIN = (0x00000000), LENGTH = (32 * 1024)
    BOOTMETA (r) : ORIGIN = (0x00008000), LENGTH = (8 * 1024)
    PARAM (r) : ORIGIN = (0x0000A000), LENGTH = (8 * 1024)
    RECOVERY (rx) : ORIGIN = (0x0000C000), LENGTH = (160 * 1024)
    APP (rx) : ORIGIN = (0x00000000), LENGTH = (256 * 1024)
    STAGING (r) : ORIGIN = (0x00074000), LENGTH = (256 * 1024)
    GOLDEN (r) : ORIGIN = (0x000B4000), LENGTH = (256 * 1024)
    RAM (rwx) : ORIGIN = (0x20000000), LENGTH = (200 * 1024)
}
SECTIONS
{
    .text :
    {
        . = ALIGN(4);
        KEEP(*(SORT_NONE(.init)))
        KEEP(*(.vector))
        . = ALIGN(4);
        *(.text.reset_entry)
        *(.text)
        *(.text*)
        *(.gnu.linkonce.t.*)
        *(.rodata)
        *(.rodata*)
        *(.gnu.linkonce.r.*)
        . = ALIGN(4);
    } > APP
    .hw_initcall :
    {
        . = ALIGN(4);
        PROVIDE(__hw_initcall_start = .);
        KEEP(*(SORT(.hw_initcall.0)))
        KEEP(*(SORT(.hw_initcall.1)))
        KEEP(*(SORT(.hw_initcall.2)))
        KEEP(*(SORT(.hw_initcall.3)))
        PROVIDE(__hw_initcall_end = .);
        . = ALIGN(4);
    } > APP
    .sw_initcall :
    {
        . = ALIGN(4);
        PROVIDE(__sw_initcall_start = .);
        KEEP(*(SORT(.sw_initcall.0)))
        KEEP(*(SORT(.sw_initcall.1)))
        KEEP(*(SORT(.sw_initcall.2)))
        KEEP(*(SORT(.sw_initcall.3)))
        KEEP(*(SORT(.sw_initcall.4)))
        PROVIDE(__sw_initcall_end = .);
        . = ALIGN(4);
    } > APP
    .test_app :
    {
        . = ALIGN(4);
        PROVIDE(__test_app_start = .);
        KEEP(*(.test_app))
        PROVIDE(__test_app_end = .);
        . = ALIGN(4);
    } > APP
    /* C++ 全局/静态构造（QP AO 静态实例）：__libc_init_array 遍历这两个数组。
       段必须位于可执行区（APP），且符号为 HIDDEN 避免被应用引用。 */
    .preinit_array :
    {
        . = ALIGN(4);
        PROVIDE_HIDDEN(__preinit_array_start = .);
        KEEP(*(.preinit_array))
        PROVIDE_HIDDEN(__preinit_array_end = .);
        . = ALIGN(4);
    } > APP
    .init_array :
    {
        . = ALIGN(4);
        PROVIDE_HIDDEN(__init_array_start = .);
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        PROVIDE_HIDDEN(__init_array_end = .);
        . = ALIGN(4);
    } > APP
    .fini_array :
    {
        . = ALIGN(4);
        PROVIDE_HIDDEN(__fini_array_start = .);
        KEEP(*(SORT(.fini_array.*)))
        KEEP(*(.fini_array))
        PROVIDE_HIDDEN(__fini_array_end = .);
        . = ALIGN(4);
    } > APP
    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data)
        *(.data*)
        *(.gnu.linkonce.d.*)
        . = ALIGN(8);
        PROVIDE(__global_pointer$ = . + 0x800);
        *(.sdata)
        *(.sdata*)
        *(.sdata2.*)
        *(.gnu.linkonce.s.*)
        . = ALIGN(8);
        *(.srodata.cst16)
        *(.srodata.cst8)
        *(.srodata.cst4)
        *(.srodata.cst2)
        *(.srodata)
        *(.srodata*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > APP
    _sidata = LOADADDR(.data);
    .bss (NOLOAD) :
    {
        . = ALIGN(4);
        _sbss = .;
        *(.sbss)
        *(.sbss*)
        *(.gnu.linkonce.sb.*)
        *(.bss)
        *(.bss*)
        *(.gnu.linkonce.b.*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM
    .noinit (NOLOAD) :
    {
        . = ALIGN(4);
        /* ------ RTT begin: 控制块固定符号，主机（OpenOCD rtt setup）从 map 取值 ------ */
        PROVIDE(_pl_rtt_cb = .);
        /* 标准 SEGGER 符号名别名：WCH OpenOCD 分支的 rtt server 按 _SEGGER_RTT
           从 ELF 取控制块地址，不提供 rtt setup 命令 */
        PROVIDE(_SEGGER_RTT = _pl_rtt_cb);
        KEEP(*(.noinit.rtt_cb))
        /* ------ RTT end ------ */
        *(.noinit)
        *(.noinit*)
        . = ALIGN(4);
    } > RAM
    _end = .;
    end = .;
    _eusrstack = ORIGIN(RAM) + LENGTH(RAM);
    _susrstack = _eusrstack - (4 * 1024);
    /* FreeRTOS WCH RISC-V port：调度器启动后把 main 栈（顶部 4KB）复用为中断栈
       （port.c 的 xISRStackTop），mscratch 指向其顶-512（portASM.S 预留 C 中断
       序言压栈）；仅 App 引用 */
    /* QK 单栈：main 栈即全部 AO/ISR 运行栈（自 _eusrstack 向下）；
       栈水位由 QK::onIdle 采样 SP，DiagAO 10s 汇总（docs/09 §QK） */
    _Min_Heap_Size = 0;
    _Min_Stack_Size = (4 * 1024);
    ASSERT(_end <= _susrstack, "RAM overflow: .bss/.noinit overlaps stack")
}
