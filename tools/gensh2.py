"""Finds the SH-2 functions of the game's SDRAM program and writes them as C (gen/sh2_*.c)."""

import sys, glob, collections
import sh2
from sh2 import sx

ROM = open(sys.argv[1], "rb").read()
OUT = sys.argv[2]
TR = sys.argv[3:]
IMG = ROM[0x20000:0x2C000]
D = sh2.Dec(IMG)
OVL = {}  # source offset -> size, found by the copy loops (literal c0000000, then the source)
import struct

for a in range(0, 0xC000 - 12, 4):
    if IMG[a : a + 4] == b"\xc0\0\0\0":
        src = struct.unpack(">I", IMG[a + 4 : a + 8])[0]
        n = struct.unpack(">H", IMG[a - 4 : a - 2])[0]
        n2 = struct.unpack(">H", IMG[a - 2 : a])[0]
        n = n2 if 0 < n2 < 0x400 else n
        if 0x06000000 <= src < 0x0600C000 and 0 < n < 0x400:
            OVL[src & 0xFFFF] = 4 * n


def ovl_of(a):
    r = [o for o, n in OVL.items() if o <= a < o + n]
    return r[0] if r else None


# ---- what ran in the reference sessions
seen = set()
jumps = collections.defaultdict(set)


def canon(x):
    if x >> 28 == 0xC:
        return (x >> 12 & 0xFFFF) + (x & 0xFFF)
    return x & 0xFFFF if x >> 24 in (6, 0x26) and x & 0x3FFFF < 0xC000 else None


for f in TR:
    for l in open(f):
        t = l.split()
        if t[0] in "MS":
            seen.add(int(t[1], 16))
        elif t[0] in ("J1", "J2"):
            a, b = canon(int(t[1], 16)), canon(int(t[2], 16))
            if b is not None:
                jumps[a].add(b)

ins = {}


def dec(a):
    if a not in ins:
        ins[a] = D.decode(a)
    return ins[a]


entries = set()
why = {}


def entry(a, w):
    if a not in entries:
        entries.add(a)
        why[a] = w
        todo.append(a)


todo = []
bad = []


def const_reg(path, reg):
    """The constant in `reg` at the end of a straight run of instructions, or None."""
    for i in reversed(path):
        if reg in i.wr:
            return getattr(i, "const", None) if i.kind == "seq" and len(i.wr) == 1 else None
    return None


class F:
    pass


funcs = {}


def table(i, path):
    """Targets of bsrf / braf through a word table read just before (mova base; mov.w @(r0,rm),rn)."""
    base = None
    for k in reversed(path):
        if getattr(k, "mova", None) is not None:
            base = k.mova
            break
        if k.lit and k.lit[1] == 4 and k.const >> 24 == 6 and k.const & 0xFFFFFF < 0xC000:
            base = k.const & 0xFFFF
            break
    if base is None:
        return None
    out = []
    lim = 0x10000
    for k in range(16):
        a = base + 2 * k
        if a >= lim:
            break
        d = sx(D.u16(a), 16)
        t = i.pc + 4 + d
        if t & 1 or not 0 <= t < 0xC000 or abs(d) > 0x800:
            break
        if t > a:
            lim = min(lim, t)
        out.append((d, t))
    return out


def build(e):
    f = F()
    f.e = e
    f.b = {}
    f.calls = {}
    f.tail = {}
    f.sw = {}
    f.labels = set()
    work = [(e, [])]
    while work:
        a, path = work.pop()
        while True:
            if a in f.b:
                f.labels.add(a)
                break
            if a != e and a in entries:
                f.b[a] = None
                f.labels.add(a)
                break  # runs into another function
            i = dec(a)
            f.b[a] = i
            path = path + [i] if len(path) < 24 else path[1:] + [i]
            if i.delay:
                sl = dec(a + 2)
                if sl.kind != "seq" or sl.lit:
                    raise sh2.Unknown("delay slot at %05x" % a)
                i.slot = sl
            k = i.kind
            if k == "seq":
                a += 2
                continue
            nxt = a + (4 if i.delay else 2)
            if k in ("bt", "bf"):
                f.labels.add(i.target)
                work.append((i.target, path))
                f.labels.add(nxt)
                a = nxt
                path = path + ([i.slot] if i.slot else [])
                continue
            if k == "bra":
                f.labels.add(i.target)
                a = i.target
                path = path + [i.slot]
                continue
            if k == "bsr":
                f.calls[i.pc] = i.target
                entry(i.target, "bsr")
                f.labels.add(nxt)
                a = nxt
                path = []
                continue
            if k in ("jsr", "jmp"):
                c = const_reg(path[:-1], i.reg)
                t = None
                if c is not None:
                    if c >> 28 == 0xC:
                        o = ovl_of(i.pc)
                        cand = {x for x in jumps.get(i.pc, ())}
                        os = {ovl_of(x) for x in cand}
                        if o is not None:
                            t = o + (c & 0xFFF)
                        elif len(os) == 1:
                            t = list(os)[0] + (c & 0xFFF)
                        elif c & 0xFFF == 0:
                            for x in OVL:
                                pass
                    elif c >> 24 in (6, 0x26) and (c & 0xFFFFFF) < 0xC000:
                        t = c & 0xFFFF
                i.ct = t
                i.cc = c
                if t is not None:
                    entry(t, k)
                for x in jumps.get(i.pc, ()):
                    entry(x, "seen")
                if k == "jmp":
                    break
                f.labels.add(nxt)
                a = nxt
                path = []
                continue
            if k in ("bsrf", "braf"):
                ts = table(i, path)
                got = jumps.get(i.pc, set())
                if ts is None:
                    ts = []
                    bad.append("no table for %s at %05x, seen %s" % (k, a, [hex(x) for x in got]))
                miss = got - {t for _, t in ts}
                if miss:
                    bad.append("table at %05x lacks %s (has %s)" % (a, [hex(x) for x in miss], [hex(t) for _, t in ts]))
                    ts += [(t - a - 4, t) for t in miss]
                f.sw[a] = ts
                if k == "bsrf":
                    for _, t in ts:
                        entry(t, k)
                    f.labels.add(nxt)
                    a = nxt
                    path = []
                    continue
                for _, t in ts:
                    f.labels.add(t)
                    work.append((t, []))
                break
            break  # rts, rte
    return f


START = [0x280, 0x288]


def run():
    for a in START:
        entry(a, "boot")
    for v in range(0x280 // 4):  # both vector tables
        x = struct.unpack(">I", IMG[4 * v : 4 * v + 4])[0]
        if v >= 2 and x >> 24 == 6 and 0x280 <= (x & 0xFFFFFF) < 0xC000 and not x & 1:
            entry(x & 0xFFFF, "vector")
    for tb, n in ((0x780, 64), (0x5C8, 16)):  # the command tables
        for k in range(n):
            x = struct.unpack(">I", IMG[tb + 4 * k : tb + 4 * k + 4])[0]
            if x >> 24 == 6 and (x & 0xFFFFFF) < 0xC000 and not x & 1:
                entry(x & 0xFFFF, "command")
    while True:
        while todo:
            e = todo.pop()
            try:
                funcs[e] = build(e)
            except sh2.Unknown as x:
                bad.append("function %05x: %s (%s)" % (e, x, why[e]))
                funcs[e] = None
        n = len(entries)
        for e in list(funcs):
            funcs[e] = build(e) if funcs[e] else None  # with the complete set of entries
        if not todo and len(entries) == n:
            break


run()
code = set()
for f in funcs.values():
    if f:
        for a, i in f.b.items():
            if i:
                code.add(a)
                if i.slot:
                    code.add(a + 2)

# ---- which registers a function needs and changes, with everything it calls
FIELD = {"r%d" % k: "s->r[%d]" % k for k in range(16)}
FIELD.update({k: "s->" + k for k in ("t", "pr", "gbr", "mach", "macl")})
ORDER = list(FIELD)
ALLR = set(FIELD)


def own(f):
    rd, wr = set(), set()
    for a, i in f.b.items():
        if i is None:
            continue
        for x in (i, i.slot):
            if x:
                rd |= x.rd
                wr |= x.wr
        if i.kind in ("bsrf", "braf", "jsr", "jmp"):
            rd.add(i.reg)
        if i.kind in ("bsr", "jsr", "bsrf"):
            wr.add("pr")
    return rd, wr


def callees(f):
    """[(address, target or None)] of calls and tail calls."""
    out = []
    for a, i in f.b.items():
        if i is None:
            out.append((a, a))
            continue
        if i.kind == "bsr":
            out.append((a, i.target))
        elif i.kind in ("jsr", "jmp"):
            out.append((a, i.ct))
        elif i.kind == "bsrf":
            out += [(a, t) for _, t in f.sw[a]] or [(a, None)]
    return out


OK = {e: f for e, f in funcs.items() if f}
for f in OK.values():
    f.rd, f.wr = own(f)
    f.trd, f.twr = set(f.rd), set(f.wr)
    f.cl = callees(f)
ch = True
while ch:
    ch = False
    for f in OK.values():
        for _, t in f.cl:
            g = OK.get(t)
            r, w = (g.trd, g.twr) if g else (ALLR, ALLR)
            if not (r <= f.trd and w <= f.twr):
                f.trd |= r
                f.twr |= w
                ch = True

POLLS = {0x610, 0x3A4E}  # waits the simple rule below does not see


def poll_loop(f, i):
    """A backward branch round a wait: only reads, no counters."""
    if i.pc in POLLS:
        return True
    if i.target is None or i.target > i.pc:
        return False
    a, reads = i.target, False
    while a <= i.pc:
        x = f.b.get(a)
        if x is None:
            return False
        for y in (x, x.slot):
            if y is None:
                continue
            if y.writes or y.kind in ("bsr", "jsr", "bsrf", "rts", "jmp", "braf"):
                return False
            if (
                (y.op & 0xF00F) in (0x6004, 0x6005, 0x6006, 0x000F, 0x400F)
                or y.op >> 12 == 7
                or y.op & 0xF0FF == 0x4010
                or y.op >> 12 == 3
                and y.op & 15 in (8, 12)
            ):
                return False
            reads |= y.reads
        a += x.len + (2 if x.delay else 0)
    return reads


def emit(f):
    o = []
    regs = (f.rd | f.wr) & ALLR
    use = [r for r in ORDER if r in regs]

    def st(which):
        return " ".join("%s = %s;" % (FIELD[r], r) for r in use if r in which)

    def ld(which):
        return " ".join("%s = %s;" % (r, FIELD[r]) for r in use if r in which)

    o.append("void %s_%05x(SH2 *s) {" % ("gen" if f.e in OWN else "sh", f.e))
    if use:
        o.append("  u32 " + ", ".join("%s = %s" % (r, FIELD[r]) for r in use) + ";")
    save = st(f.wr)

    def call(t, ret, dyn=None, known=(), dyn_abs=True):
        g = OK.get(t) if t is not None else None
        rd, wr = (g.trd, g.twr) if g else (ALLR, ALLR)
        if g and not dyn:
            c = "sh_%05x(s);" % t
        else:
            c = "sh_call(s, %s);" % (dyn or "0x%xu" % (0x06000000 + t))
        known = [x for x in known if x in OK]
        here = ovl_of(f.e)

        def ADR(x):
            return 0xC0000000 + x - here if here is not None and here == ovl_of(x) and dyn_abs else 0x06000000 + x

        if known and dyn:
            c = "switch (%s) { %s default: %s }" % (
                dyn,
                " ".join("case 0x%xu: sh_%05x(s); break;" % (ADR(x), x) for x in sorted(set(known))),
                c,
            )
        later = st((f.wr - wr) - rd)
        return [
            "%s %s" % (st(f.wr & (rd | wr)), c),
            "if (UNLIKELY(s->pc != 0x%xu)) { UNW(s, 0x%xu); %s return; }" % (ret, ret, later),
            ld(wr & regs),
        ]

    addrs = sorted(f.b)
    slots = {a + 2 for a, i in f.b.items() if i and i.delay}
    if addrs[0] != f.e:
        o.append("  goto L%05x;" % f.e)
    for n, a in enumerate(addrs):
        i = f.b[a]
        if a in f.labels or a == f.e:
            o.append(" L%05x:;" % a)
        if i is None:
            o.append("  %s sh_%05x(s); return;" % (save, a))
            continue
        for ln in PATCH.get(a, ()):
            o.append("  " + ln)
        sl = " ".join(i.slot.c) if i.slot else ""
        ret = 0x06000000 + a + 4
        k = i.kind
        nxt = a + (4 if i.delay else 2)
        P = "POLL(s, 0x%05x); " % a if k in ("bra", "bt", "bf") and poll_loop(f, i) else ""
        if P:
            polls.add(a)
        if k == "seq":
            for c in i.c:
                o.append("  " + c)
        elif k in ("bt", "bf"):
            if sl:
                o.append("  { u32 c = %s; %s if (c) { %sgoto L%05x; } }" % (i.cond, sl, P, i.target))
            else:
                o.append("  if (%s) { %sgoto L%05x; }" % (i.cond, P, i.target))
        elif k == "bra":
            o.append("  %s %sgoto L%05x;" % (sl, P, i.target))
        elif k == "bsr":
            o.append("  pr = 0x%xu; %s" % (ret, sl))
            o += ["  " + x for x in call(i.target, ret)]
        elif k == "jsr":
            if i.ct is not None:
                o.append("  pr = 0x%xu; %s" % (ret, sl))
                o += ["  " + x for x in call(i.ct, ret)]
            else:
                o.append("  { u32 a_ = %s; pr = 0x%xu; %s" % (i.reg, ret, sl))
                o += ["  " + x for x in call(None, ret, "a_", jumps.get(a, ()))]
                o.append("  }")
        elif k == "jmp":
            if i.ct is not None:
                o.append("  %s %s sh_%05x(s); return;" % (sl, save, i.ct))
            else:
                o.append("  { u32 a_ = %s; %s %s sh_call(s, a_); return; }" % (i.reg, sl, save))
        elif k == "bsrf":
            o.append("  { u32 a_ = 0x%xu + %s; pr = 0x%xu; %s" % (ret, i.reg, ret, sl))
            o += ["  " + x for x in call(None, ret, "a_", [t for _, t in f.sw[a]], False)]
            o.append("  }")
        elif k == "braf":
            o.append("  { u32 a_ = %s; %s switch (a_) {" % (i.reg, sl))
            o.append(
                "  "
                + " ".join("case 0x%xu: goto L%05x;" % (d & 0xFFFFFFFF, t) for d, t in dict(f.sw[a]).items())
                + ' default: unported("sh2 braf", 0x%xu + a_); } }' % ret
            )
        elif k == "rts":
            o.append("  { u32 a_ = pr; %s %s s->pc = a_; return; }" % (sl, save))
        elif k == "rte":
            o.append('  unported("rte", 0x%xu);' % a)
        if k in ("seq", "bt", "bf", "bsr", "jsr", "bsrf"):
            if nxt not in f.b:
                o.append('  unported("end", 0x%xu);' % nxt)
            elif n + 1 >= len(addrs) or addrs[n + 1] != nxt:
                o.append("  goto L%05x;" % nxt)
                need.add((f.e, nxt))
    o.append("}")
    return o


polls = set()
need = set()
# The game rewrites three words of its back-face test for the mirrored courses (0x06002c20): neg r0,r0 before the test.
# Functions written by hand in src/poly.c and src/geo.c; the translated ones stay beside them as gen_xxxxx.
OWN = {0xEB4, 0xFA8, 0x1924, 0x11B4, 0x2514, 0x254C, 0x350A, 0x4480}
PATCH = {0x2800: ["r0 |= s->fade;"], 0x2844: ["r0 |= s->fade;"], 0x2880: ["if (DA16(0x334) == 0x600b) r0 = 0u - r0;"]}

if OUT == "-":
    print("overlays", {hex(k): hex(v) for k, v in OVL.items()})
    print(
        "functions",
        len(entries),
        "instructions",
        len(code),
        "seen",
        len(seen),
        "seen but not found",
        len(seen - code),
        [hex(x) for x in sorted(seen - code)][:40],
    )
    print("\n".join(bad))
    ind = [
        (hex(a), i.kind, hex(i.cc) if i.cc is not None else None, [hex(x) for x in jumps.get(a, ())])
        for f in funcs.values()
        if f
        for a, i in f.b.items()
        if i and i.kind in ("jsr", "jmp") and i.ct is None
    ]
    print("indirect", len(ind))
    print("\n".join(map(str, sorted(set(map(str, ind))))))

if OUT != "-":
    body = {}
    for e in sorted(OK):
        body[e] = emit(OK[e])
    for e, n in need:  # labels wanted by gotos past the end of a block
        if n not in OK[e].labels:
            OK[e].labels.add(n)
    body = {e: emit(OK[e]) for e in sorted(OK)}
    h = ["// Written by tools/gensh2.py: the SH-2 functions of the game.", "#pragma once", '#include "sh2_rt.h"'] + [
        "void sh_%05x(SH2 *);" % e for e in sorted(OK)
    ]
    open(OUT + "/sh2_fn.h", "w").write("\n".join(h) + "\n")
    open(OUT + "/gen_own.h", "w").write(
        "#pragma once\n" + '#include "sh2_rt.h"\n' + "".join("void gen_%05x(SH2 *);\n" % e for e in sorted(OWN))
    )
    parts = collections.defaultdict(list)
    for e in body:
        parts[e >> 12].append(e)
    for p, es in parts.items():
        t = ["// Written by tools/gensh2.py: SH-2 program 0x0600%x000-0x0600%xfff." % (p, p), '#include "sh2_fn.h"', ""]
        for e in es:
            t += (
                [
                    "// 0x%08x%s"
                    % (0x06000000 + e, "" if ovl_of(e) is None else " (runs at 0x%08x)" % (0xC0000000 + e - ovl_of(e)))
                ]
                + body[e]
                + [""]
            )
        open("%s/sh2_%x.c" % (OUT, p), "w").write("\n".join(t))
    t = (
        ['#include "sh2_fn.h"', "const struct ShFn sh_table[] = {"]
        + ["  {0x%x, sh_%05x}," % (e, e) for e in sorted(OK)]
        + ["};", "const int sh_count = %d;" % len(OK), "const struct ShOvl sh_ovl[] = {"]
        + ["  {0x%x, 0x%x}," % x for x in sorted(OVL.items())]
        + ["};", "const int sh_novl = %d;" % len(OVL)]
    )
    open(OUT + "/sh2_table.c", "w").write("\n".join(t) + "\n")
    print("functions", len(OK), "polls", sorted(hex(x) for x in polls))
    print("\n".join(bad))
