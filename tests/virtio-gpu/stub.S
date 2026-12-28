/* Guest mailbox: host writes op/addr/val/size-less request, then bumps req.
 * 0x40200000: req, +4 ack, +8 op (1=read32 2=write32), +16 addr, +24 val */
.globl _start
_start:
    movz x0, #0x4020, lsl #16
    str  wzr, [x0, #4]
    mov  w9, #0
1:  ldr  w1, [x0]
    cmp  w1, w9
    b.eq 1b
    dmb  sy
    ldr  w2, [x0, #8]
    ldr  x3, [x0, #16]
    cmp  w2, #1
    b.ne 2f
    ldr  w4, [x3]
    str  w4, [x0, #24]
    b    3f
2:  ldr  w4, [x0, #24]
    str  w4, [x3]
3:  dmb  sy
    mov  w9, w1
    str  w9, [x0, #4]
    b    1b
