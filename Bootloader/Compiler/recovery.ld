       
ENTRY(_start)
MEMORY
{
    BOOT (rx) : ORIGIN = (0x00000000), LENGTH = (32 * 1024)
    BOOTMETA (r) : ORIGIN = (0x00008000), LENGTH = (8 * 1024)
    PARAM (r) : ORIGIN = (0x0000A000), LENGTH = (8 * 1024)
    RECOVERY (rx) : ORIGIN = (0x0000C000), LENGTH = (160 * 1024)
    APP (rx) : ORIGIN = (0x00034000), LENGTH = (256 * 1024)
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
    } > RECOVERY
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
    } > RECOVERY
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
    } > RECOVERY
    .test_app :
    {
        . = ALIGN(4);
        PROVIDE(__test_app_start = .);
        KEEP(*(.test_app))
        PROVIDE(__test_app_end = .);
        . = ALIGN(4);
    } > RECOVERY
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
    } > RAM AT > RECOVERY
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
        *(.noinit)
        *(.noinit*)
        . = ALIGN(4);
    } > RAM
    _end = .;
    end = .;
    _eusrstack = ORIGIN(RAM) + LENGTH(RAM);
    _susrstack = _eusrstack - (8 * 1024);
    _Min_Heap_Size = 0;
    _Min_Stack_Size = (8 * 1024);
    ASSERT(_end <= _susrstack, "RAM overflow: .bss/.noinit overlaps stack")
}
