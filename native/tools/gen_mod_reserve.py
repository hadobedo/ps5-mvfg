#!/usr/bin/env python3
"""Generate native/one/mod_reserve.h's MR_VIPATCH table from VI-Patch's src/patches.h: every line of every feature that
overlaps the game's code padding (0x8f69300..0x8f6c000); Custom radio: its whole asm cave. Usage: gen_mod_reserve.py patches.h out.h sha"""
import re, sys
src, outp, sha = sys.argv[1], sys.argv[2], sys.argv[3]
s = open(src).read()
def table(name):
    i = s.index('static const struct pline %s[] = {' % name); j = s.index('\n};', i)
    return [(int(m.group(1), 16), int(m.group(2))) for m in re.finditer(r'\{0x([0-9a-fA-F]+), (\d+), "', s[i:j])]
g = s[s.index('GROUPS[] = {'):]; g = g[:g.index('};')]
LO, HI = 0x8f69300, 0x8f6c000
rows = []
for m in re.finditer(r'\{"([^"]+)", \d+, [^,]+, (g[A-Za-z0-9_]+)\}', g):
    rs = [r for r in table(m.group(2)) if r[0] < HI and r[0] + r[1] > LO]
    if m.group(1) == 'Custom radio':
        # its whole asm cave, and the inject-mode radio's code (vipatch.c, written once the radio list is stable, after
        # our code is placed): icon hook (radioinject/icon.ld), the no-song-line cave, the wave-player cave (ri.c)
        rs = [(0x8f6b400, 0x480), (0x8f6ae70, 312), (0x8f6afe0, 20), (0x8f6b9a0, 591)]
    rows += ['    {"%s", %#xu, %du},' % (m.group(1), va, n) for va, n in rs]
old = open(outp).read()
a = old.index('} MR_VIPATCH[] = {\n') + len('} MR_VIPATCH[] = {\n'); b = old.index('\n};', a)
new = old[:a] + '\n'.join(rows) + old[b:]
new = re.sub(r'src/patches.h at [0-9a-f]+', 'src/patches.h at ' + sha, new)
new = new.replace("the lines of each feature inside the padding", "the lines of each feature overlapping the padding")
open(outp, 'w').write(new)
print(len(rows), 'ranges')
