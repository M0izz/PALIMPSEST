    .section .text.entry, "ax"
    .global _entry_jump
_entry_jump:
    j _start

    .section .text.start, "ax"
    .global _start
_start:
    la sp, _main_stack_top

    /* Copy .data from RRAM LMA to SRAM VMA */
    la t0, _data_lma
    la t1, _data_start
    la t2, _data_end
1:
    bgeu t1, t2, 2f
    lw t3, 0(t0)
    sw t3, 0(t1)
    addi t0, t0, 4
    addi t1, t1, 4
    j 1b

    /* Zero .bss in SRAM */
2:
    la t1, _bss_start
    la t2, _bss_end
3:
    bgeu t1, t2, 4f
    sw zero, 0(t1)
    addi t1, t1, 4
    j 3b

4:
    call main

    .global test_done
test_done:
    j test_done
