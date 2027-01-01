ENTRY(_start)

PHDRS
{
    requests PT_LOAD FLAGS(6);
    text     PT_LOAD FLAGS(5);
    rodata   PT_LOAD FLAGS(4);
    data     PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0xffffffff80000000;
    .requests : AT(ADDR(.requests) - 0xffffffff80000000 + 0x100000) {
        KEEP(*(.requests_start_marker))
        KEEP(*(.requests))
        KEEP(*(.requests_end_marker))
    } :requests

    . = ALIGN(4096);
    .text : AT(ADDR(.text) - 0xffffffff80000000 + 0x100000) {
        *(.text .text.*)
    } :text

    . = ALIGN(4096);
    .rodata : AT(ADDR(.rodata) - 0xffffffff80000000 + 0x100000) {
        *(.rodata .rodata.*)
        . = ALIGN(8);
        __initcall_driver_start = .;
        KEEP(*(.initcall.driver))
        __initcall_driver_end = .;
        __display_drivers_start = .;
        KEEP(*(.drivers.display))
        __display_drivers_end = .;
    } :rodata

    . = ALIGN(4096);
    .data : AT(ADDR(.data) - 0xffffffff80000000 + 0x100000) {
        *(.data .data.*)
    } :data
    .ksyms : AT(ADDR(.ksyms) - 0xffffffff80000000 + 0x100000) {
        __ksyms_start = .;
        KEEP(*(.ksyms .ksyms.*))
        BYTE(0)
        . = ALIGN(8);
        __ksyms_area = .;
        . = . + 8192 * 64 + 64;
        __ksyms_end = .;
    } :data
    .bss : AT(ADDR(.bss) - 0xffffffff80000000 + 0x100000) {
        *(COMMON)
        *(.bss .bss.*)
    } :data
    _kernel_end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
