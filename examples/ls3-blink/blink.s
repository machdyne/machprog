; ls3-blink: the first firmware for an LS3 (MSP430FR2433), and a test of
; updates over the Sechs bus. At every power-up it blinks the LED (P2.7,
; active low) five times, then jumps to the ROM BSL (0x1000), which
; answers at 0x48 on pins A and B for about 10 s. So the module stays
; programmable with machprog msp430 ... --password blink.txt, without the
; TEST pin. Machdyne BASIC would jump to the BSL on a Sechs command.
;
; Position-independent (relative jumps only); mktxt.py places it at
; 0xC400 with the reset vector. MCLK is about 1 MHz after reset.

        .text
start:
        mov.w   #0x5a80, &0x01cc        ; WDTCTL = WDTPW | WDTHOLD
        bic.w   #1, &0x0130             ; PM5CTL0: unlock the I/O pins (LOCKLPM5)
        bis.b   #0x80, &0x0205          ; P2DIR: P2.7 output
        bis.b   #0x80, &0x0203          ; P2OUT: LED off
        mov.w   #10, r14                ; 10 toggles = 5 blinks
toggle:
        xor.b   #0x80, &0x0203          ; P2OUT ^= BIT7
        mov.w   #3, r13                 ; about 0.45 s
outer:
        mov.w   #50000, r15
inner:
        dec.w   r15                     ; 3 cycles a turn
        jnz     inner
        dec.w   r13
        jnz     outer
        dec.w   r14
        jnz     toggle
        bis.b   #0x80, &0x0203          ; LED off
        dint
        nop
        br      #0x1000                 ; the ROM BSL
