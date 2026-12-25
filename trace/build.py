# SPDX-License-Identifier: MIT
"""usage: build.py ORIGINAL.fw OUT.bin  - a copy of the firmware whose register accesses end in the recorder (for this device only)"""
import struct, sys
b = bytearray(open(sys.argv[1], 'rb').read())
def patch(o, old, new):
    assert struct.unpack_from('<I', b, o)[0] == old, hex(o); struct.pack_into('<I', b, o, new)
patch(0x0b8, 0xe59f0238, 0xe51ff004)          # data abort: ldr pc, [pc, #-4]
patch(0x0bc, 0xe3a01044, 0x02f00000)
patch(0x01c, 0xea000047, 0xe59ff09c)          # fast interrupt: ldr pc, [pc, #0x9c], to the recorder first
patch(0x0c0, 0xe1a01401, 0x02f00004)
patch(0x248, 0xe3800203, 0xe3800403)          # region 7, the registers: no access; region 6, the log: full
open(sys.argv[2], 'wb').write(b)
