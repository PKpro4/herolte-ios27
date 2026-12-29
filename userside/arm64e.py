#!/usr/bin/env python3
"""arm64e.py IN OUT: a plain arm64 bundle or library labelled arm64e, for programs of iOS that take no other.

iOS 27's audio server is arm64e and looks at a sound plug-in's architecture before it loads it: a plain arm64 one is passed
over without a word. The Galaxy S7's cores have no pointer authentication, so the code stays as it is (ARMv8.0); only the
label changes, and the chained fixups' format with it: dyld takes an arm64e file's 8-byte steps only. Sign the file after this.
"""
import struct, sys

LC_SEGMENT_64, LC_CHAINED = 0x19, 0x80000034
FROM = 6                # DYLD_CHAINED_PTR_64_OFFSET: 4-byte steps
TO = 12                 # DYLD_CHAINED_PTR_ARM64E_USERLAND24: 8-byte steps, offsets from the image's start


def convert(data):
    b = bytearray(data)
    magic, cpu, sub, kind, ncmds = struct.unpack_from('<5I', b)
    if (magic, cpu, sub) != (0xfeedfacf, 0x0100000c, 0):
        raise SystemExit('not a plain arm64 file')
    p, segments, fix = 32, [], None
    for _ in range(ncmds):
        cmd, size = struct.unpack_from('<II', b, p)
        if cmd == LC_SEGMENT_64:
            segments.append(struct.unpack_from('<4Q', b, p + 24))      # vmaddr, vmsize, fileoff, filesize
        elif cmd == LC_CHAINED:
            fix = struct.unpack_from('<I', b, p + 8)[0]
        p += size
    if fix is None:
        raise SystemExit('no chained fixups')
    starts = fix + struct.unpack_from('<I', b, fix + 4)[0]
    rebases = binds = 0
    for i in range(struct.unpack_from('<I', b, starts)[0]):
        at = struct.unpack_from('<I', b, starts + 4 + 4 * i)[0]
        if at == 0:
            continue
        at += starts
        page, form = struct.unpack_from('<HH', b, at + 4)
        pages = struct.unpack_from('<H', b, at + 20)[0]
        if form != FROM:
            raise SystemExit(f'pointer format {form}, not {FROM}')
        struct.pack_into('<H', b, at + 6, TO)
        for k in range(pages):
            first = struct.unpack_from('<H', b, at + 22 + 2 * k)[0]
            if first == 0xffff:
                continue
            q = segments[i][2] + k * page + first
            while True:
                v = struct.unpack_from('<Q', b, q)[0]
                step = (v >> 51 & 0xfff) * 4
                if q % 8 or step % 8:
                    raise SystemExit('a pointer that is not on 8 bytes')
                if v >> 63:                                     # bind: ordinal 24, addend 8
                    new = (v & 0xffffff) | (v >> 24 & 0xff) << 32 | 1 << 62
                    binds += 1
                else:                                           # rebase: target 36, the top byte 8
                    new = (v & 0xfffffffff) | (v >> 36 & 0xff) << 43
                    rebases += 1
                struct.pack_into('<Q', b, q, new | (step // 8) << 51)
                if step == 0:
                    break
                q += step
    struct.pack_into('<I', b, 8, 0x80000002)                       # arm64e, the pointer authentication's first version
    print(f'arm64e: {rebases} pointers of its own, {binds} of others')
    return bytes(b)


if __name__ == '__main__':
    out = convert(open(sys.argv[1], 'rb').read())
    open(sys.argv[2], 'wb').write(out)
