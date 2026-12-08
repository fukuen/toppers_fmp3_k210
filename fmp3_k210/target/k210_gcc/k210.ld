/*
 * TOPPERS/FMP3 K210 (Maixduino) linker script
 *
 * Single-core Phase 1: everything is placed in cached MEM0.  The image is
 * loaded by the K210 boot ROM at 0x8000_0000.  .bss is cleared by the
 * common start.S (TOPPERS_OMIT_BSS_INIT is NOT defined for K210).
 */
OUTPUT_ARCH(riscv)
ENTRY(toppers_start)

MEMORY
{
    ram (rwx) : ORIGIN = 0x80000000, LENGTH = 4M
}

SECTIONS
{
    .text : ALIGN(16)
    {
        KEEP(*(.text.start))
        *(.text .text.*)
        *(.rodata .rodata.*)
        *(.srodata .srodata.*)
    } > ram

    .sdata : ALIGN(8)
    {
        *(.sdata .sdata.*)
    } > ram

    __global_pointer$ = ADDR(.sdata) + 0x800;

    .data : ALIGN(8)
    {
        __data_start = .;
        *(.data .data.*)
        *(.kernel_data .kernel_data.* .kernel_data*)
        __data_end = .;
    } > ram

    __idata_start = LOADADDR(.data);
    __idata_end = LOADADDR(.data) + SIZEOF(.data);

    .bss : ALIGN(8)
    {
        __sbss_start = .;
        *(.sbss .sbss.*)
        __sbss_end = .;
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __bss_end = .;
    } > ram

    /*
     * Task/interrupt stacks allocated by the cfg (class stack sections).
     * NOLOAD: the boot ROM does not load them and start.S does not clear
     * them.
     */
    .stack (NOLOAD) : ALIGN(16)
    {
        *(.stack .stack.* .stack_*)
        . = ALIGN(16);
    } > ram

    /*
     * AMP hart1 stack (NOLOAD, 16 KiB).
     */
    .amp_stack (NOLOAD) : ALIGN(16)
    {
        _amp_stack_bottom = .;
        . = . + 0x4000;
        _amp_stack_top = .;
    } > ram

    _end = .;

    ASSERT(_end <= 0x80400000,
           "K210 image/stack overlaps uncached MEM1 (0x80400000)")
}
