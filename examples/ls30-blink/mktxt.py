#!/usr/bin/env python3
# blink.bin (the .text bytes) -> blink.txt (TI-TXT at 0xC400, with the reset vector)
import sys
code = open(sys.argv[1], 'rb').read()
org = 0xC400
out = ['@%04X' % org]
for i in range(0, len(code), 16):
    out.append(' '.join('%02X' % b for b in code[i:i + 16]))
out += ['@FFFE', '%02X %02X' % (org & 0xFF, org >> 8), 'q']
open(sys.argv[2], 'w').write('\n'.join(out) + '\n')
