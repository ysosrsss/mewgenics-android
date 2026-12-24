#!/usr/bin/env python3
"""Writes the table of runtime/src/mew_find.c: how to know the game's hot functions in a build nobody has listed.
    tools/mew_signatures.py ref/Mewgenics.exe ref/beta/Mewgenics.exe
Per function: its length, which bytes to ignore (addresses that move between builds: calls and jumps that leave the
function, data) and a hash of the others. No code of the game is written out. Every executable given must
agree, or it stops. Addresses come from runtime/src/mew_build.c, in the order of the executables there. Needs objdump."""
import re, struct, subprocess, sys

NAMES = ['malloc', 'realloc', 'free', 'strmap_find', 'memcmp', 'memmove', 'dxt5', 'tinfl', 'make_sound', 'play_sound',
         'file_sum', 'filebuf_read', 'find_child', 'sql_get', 'sql_finalize', 'sql_changes', 'mix_submix']
BASE = 0x140000000
src = open(__file__.rsplit('/', 2)[0] + '/runtime/src/mew_build.c').read()

def image(path):
    d = open(path, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3c)[0]; opt = pe + 24
    o = opt + struct.unpack_from('<H', d, pe + 20)[0]
    secs = [struct.unpack_from('<IIII', d, o + 40 * i + 8) for i in range(struct.unpack_from('<H', d, pe + 6)[0])]
    off = lambda r: next(rp + r - va for vs, va, rs, rp in secs if va <= r < va + max(vs, rs))
    pd, ps = struct.unpack_from('<II', d, opt + 136)
    fn = {}
    for i in range(ps // 12):
        a, b, u = struct.unpack_from('<III', d, off(pd) + 12 * i)
        fn[a] = (b, d[off(u)] >> 3 & 4)                      # end, UNW_FLAG_CHAININFO
    return d, off, fn

def signature(path, img, va):
    d, off, fn = img
    r = va - BASE; end = fn[r][0] if r in fn else r + d[off(r):off(r) + 64].index(b'\xc3\xcc') + 1      # a leaf is not listed
    while end in fn and fn[end][1]: end = fn[end][0]          # the rest of a function split in several entries
    n = end - r; code = d[off(r):off(r) + n]; skip = []
    out = subprocess.run(['objdump', '-d', '-M', 'intel', '-w', f'--start-address={va}', f'--stop-address={va + n}', path],
                         capture_output=True, text=True, check=True).stdout
    for m in re.finditer(r'^\s*([0-9a-f]+):\t((?:[0-9a-f]{2} )+)\s*(.*)$', out, re.M):
        if int(m[1], 16) - va >= n: break
        at = int(m[1], 16); raw = bytes.fromhex(m[2]); ins = m[3]
        if t := re.search(r'# (?:0x)?([0-9a-f]+)', ins): disp = int(t[1], 16) - at - len(raw)          # [rip+x]
        elif t := re.match(r'(?:call|j\w+)\s+(?:0x)?([0-9a-f]+)', ins):
            if va <= int(t[1], 16) < va + n: continue
            disp = int(t[1], 16) - at - len(raw)
        elif (t := re.search(r'\[[^\]]*\+0x([0-9a-f]+)\]', ins)) and int(t[1], 16) >= 0x1000:
            disp = int(t[1], 16)                                                                     # table in the image
            if r < disp < r + n: n = disp - r                                                        # its own: the code ends there
        else: continue
        k = raw.rfind(struct.pack('<i', disp))
        assert k > 0, m[0]
        skip.append(at - va + k)
    skip = [i for i in skip if i + 4 <= n]
    ignored = {i + j for i in skip for j in range(4)}
    h = 0xcbf29ce484222325
    for i, b in enumerate(code[:n]):
        if i not in ignored: h = (h ^ b) * 0x100000001b3 & (1 << 64) - 1
    return n, tuple(skip), h, code[:4].hex()

sigs = []
for k, path in enumerate(sys.argv[1:]):
    img = image(path)
    sigs.append([signature(path, img, int(re.findall(r'\.%s = (0x[0-9a-f]+)' % n, src)[k], 16)) for n in NAMES])
for n, *s in zip(NAMES, *sigs):
    if len(set(s)) != 1: sys.exit(f'{n} is not the same code in all of them: {s}')
print('/* tools/mew_signatures.py writes this */')
for n, (ln, skip, h, first) in zip(NAMES, sigs[0]):
    print(f'{{ offsetof(MewBuild, {n}), {ln}, 0x{int.from_bytes(bytes.fromhex(first), "little"):08x}, 0x{h:016x}ull, {len(skip)}, {{ {", ".join(map(str, skip)) or 0} }} }},')
