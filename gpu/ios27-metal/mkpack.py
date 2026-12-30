#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""mkpack.py OUT DIR... : one file (MM_SHADER_PACK) of the shader cache entries in DIRs, <key in hex>.bin (code) and .fn (what was read of a function) each. What it holds is compiled
from Apple's shader library: never in git."""
import os, struct, sys
e = {}
for d in sys.argv[2:]:
    for f in os.listdir(d):
        if f.endswith(('.bin', '.fn')) and len(f.split('.')[0]) == 64:
            b = open(os.path.join(d, f), 'rb').read(); k = bytes.fromhex(f[:64])
            at = 24 if f.endswith('.bin') else 16; assert b[:8] == (b'mmshade1' if at == 24 else b'mmfunct1') and b[at:at + 32] == k and e.get(k, b) == b, f
            e[k] = b
at = 16 + 48 * len(e); idx = []; body = []
for k in sorted(e):
    idx.append(k + struct.pack('<QQ', at, len(e[k]))); body.append(e[k]); at += len(e[k])
open(sys.argv[1], 'wb').write(b'mmpack01' + struct.pack('<II', len(e), 0) + b''.join(idx) + b''.join(body))
print(len(e), 'shaders and functions,', at, 'bytes')
