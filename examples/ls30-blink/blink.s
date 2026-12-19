; ls30-blink: a first firmware for an LS30 (MSP430FR2433, the LS3 V0
; boards), and a test of the two ways back into the ROM bootloader (BSL)
; that every LS30 firmware needs, since the TEST pin cannot be reached:
;
; 1. The rescue window, as in Machdyne BASIC's LS30 firmware: for about
;    300 ms after reset the module answers at 0x48 on A and B, and a master
;    that addresses it there (machprog msp430, waiting) gets the BSL.
; 2. Otherwise it blinks the LED (P2.7, active low) five times and jumps
;    to the BSL itself, which then answers at 0x48 for about 10 s.
;
; With machprog waiting, plug the module in: no blinks means the rescue
; window worked; five blinks first means only the fallback did.
;
; Position-independent (relative jumps only); mktxt.py places it at
; 0xC400 with the reset vector. MCLK is about 1 MHz after reset.

        .text
start:
        mov.w   #0x5a80, &0x01cc        ; WDTCTL = WDTPW | WDTHOLD
        bic.w   #1, &0x0130             ; PM5CTL0: unlock the I/O pins

        ; the rescue window: eUSCI_B0 an I2C target at 0x48 on P1.2/P1.3
        mov.w   #0x0001, &0x0540        ; UCB0CTLW0 = UCSWRST
        mov.w   #0x0701, &0x0540        ; UCSWRST | UCMODE_3 (I2C) | UCSYNC
        mov.w   #0x0448, &0x0554        ; UCB0I2COA0 = 0x48 | UCOAEN
        bis.b   #0x0c, &0x020a          ; P1SEL0: P1.2 SDA, P1.3 SCL
        bic.w   #1, &0x0540             ; running
        mov.w   #300, r13               ; about 300 ms
rw_ms:
        mov.w   #125, r15               ; about 1 ms (8 cycles a turn)
rw_poll:
        bit.w   #0x0004, &0x056c        ; UCB0IFG: UCSTTIFG, addressed?
        jnz     rescue
        dec.w   r15
        jnz     rw_poll
        dec.w   r13
        jnz     rw_ms
        mov.w   #0x0001, &0x0540        ; nobody: the I2C off again
        bic.b   #0x0c, &0x020a

        ; five blinks
        bis.b   #0x80, &0x0205          ; P2DIR: P2.7 output
        bis.b   #0x80, &0x0203          ; P2OUT: LED off
        mov.w   #10, r14                ; 10 toggles = 5 blinks
toggle:
        xor.b   #0x80, &0x0203
        mov.w   #3, r13                 ; about 0.45 s
outer:
        mov.w   #50000, r15
inner:
        dec.w   r15
        jnz     inner
        dec.w   r13
        jnz     outer
        dec.w   r14
        jnz     toggle
        bis.b   #0x80, &0x0203          ; LED off
        jmp     to_bsl

rescue:
        bit.w   #0x0010, &0x0540        ; UCTR: the master reads?
        jz      1f
        mov.w   #0x00ff, &0x054e        ; then one byte for it
1:      mov.w   #20000, r15             ; wait for the stop (UCBBUSY)
2:      bit.w   #0x0010, &0x0548
        jz      to_bsl
        dec.w   r15
        jnz     2b
to_bsl:
        dint
        nop
        mov.w   #0x0001, &0x0540        ; the BSL sets the I2C up itself
        br      #0x1000                 ; the ROM BSL
