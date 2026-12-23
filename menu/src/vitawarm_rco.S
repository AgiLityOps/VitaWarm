    .section .rodata
    .align 4
    .global vitawarm_rco_start
    .global vitawarm_rco_end
vitawarm_rco_start:
    .incbin "vitawarm.rco"
vitawarm_rco_end:
