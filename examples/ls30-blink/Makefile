# needs LLVM with the MSP430 target (llvm-mc, llvm-objcopy) and python3
blink.txt : blink.s mktxt.py
	llvm-mc -triple=msp430 -filetype=obj blink.s -o blink.o
	llvm-objcopy -O binary --only-section=.text blink.o blink.bin
	python3 mktxt.py blink.bin blink.txt
	rm -f blink.o blink.bin

clean :
	rm -f blink.o blink.bin
