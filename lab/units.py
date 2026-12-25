# SPDX-License-Identifier: MIT
"""usage: units.py FILE.bit [FROM TO]  - HEVC units: number, type, layer, size"""
import re, sys
b = open(sys.argv[1], 'rb').read(); T = {0:'TRAIL_N',1:'TRAIL_R',2:'TSA_N',3:'TSA_R',4:'STSA_N',5:'STSA_R',6:'RADL_N',7:'RADL_R',8:'RASL_N',9:'RASL_R',16:'BLA_W_LP',17:'BLA_W_RADL',18:'BLA_N_LP',19:'IDR_W_RADL',20:'IDR_N_LP',21:'CRA',32:'VPS',33:'SPS',34:'PPS',35:'AUD',36:'EOS',37:'EOB',38:'FD',39:'SEI',40:'SEI_SUFFIX'}
p = [m.start() for m in re.finditer(b'\0\0\1', b)]; o = []
for i, q in enumerate(p):
    t = b[q + 3] >> 1 & 63; e = p[i + 1] if i + 1 < len(p) else len(b); f = b[q + 5] >> 7 if t < 32 else 0
    o.append(T.get(t, str(t)) + (f"/{(b[q+4]&7)-1}" if (b[q + 4] & 7) > 1 else '') + ('' if t >= 32 or f else '+'))
a, z = (int(x) for x in sys.argv[2:4]) if len(sys.argv) > 3 else (0, len(o)); print(len(o), ' '.join(o[a:z]))
