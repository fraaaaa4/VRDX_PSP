"""Finds the 68000 functions of the game and writes them as C (gen/m68k_*.c)."""

import sys, collections, struct, re, glob
import m68k
from m68k import ALL

ROM = open(sys.argv[1], "rb").read()
OUT = sys.argv[2]
TR = sys.argv[3:]
D = m68k.Dec(ROM)
seen = set()
jumps = collections.defaultdict(set)


def canon(x):
    if x < 0x400000:
        return x
    if 0x880000 <= x < 0x900000:
        return x - 0x880000
    return None


for f in TR:
    for l in open(f):
        t = l.split()
        if t[0] == "P":
            seen.add(int(t[1], 16))
        elif t[0] == "J0":
            a, b = canon(int(t[1], 16)), canon(int(t[2], 16))
            if b is not None and b < 0x80000:
                jumps[a if a is not None else int(t[1], 16)].add(b)

ins = {}
bad = []


def dec(a):
    if a not in ins:
        D.base = 0x880000 if a >= 0x832 else 0
        ins[a] = D.decode(a)
    return ins[a]


entries = {}
todo = []


def entry(a, w):
    if a not in entries:
        entries[a] = w
        todo.append(a)


class F:
    pass


funcs = {}


def jtable(i, path):
    """jmp / jsr d(pc,dn) into a table of bra.w, or lea table / movea.l (table,dn) / jsr (an): the targets."""
    e = i.jaddr
    out = []
    if getattr(e, "pcidx", None) is not None:  # a table of branches
        a = canon(e.pcidx & 0xFFFFFF)
        while a is not None and len(out) < 64:
            op = D.u16(a)
            if op == 0x6000 or op == 0x4EFA:
                out.append(a)
                a += 4
            elif op >> 8 == 0x60 and op & 255:
                out.append(a)
                a += 2
            elif op == 0x4EF9:
                out.append(a)
                a += 6
            elif op == 0x4E75:
                out.append(a)
                a += 2
            else:
                break
    return out


def longs(a):
    """A table of code addresses at ROM offset a."""
    out = []
    while a + 4 <= 0x80000 and len(out) < 128:
        t = D.u32(a)
        c = canon(t) if 0x880000 <= t < 0x8B8000 else None
        if c is None or c & 1:
            break
        out.append(c)
        a += 4
    return out


def build(e):
    f = F()
    f.e = e
    f.b = {}
    f.labels = set()
    f.jt = {}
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
                break
            i = dec(a)
            f.b[a] = i
            path = (path + [i])[-12:]
            k = i.kind
            nxt = a + i.len
            if k == "seq":
                a = nxt
                continue
            if k in ("bcc", "dbcc"):
                if i.kind == "dbcc" and i.cond == "1":
                    a = nxt
                    continue
                f.labels.add(i.target)
                work.append((i.target, path))
                a = nxt
                continue
            if k == "bra":
                f.labels.add(i.target)
                a = i.target
                continue
            if k == "bsr":
                entry(i.target, "bsr from %05x" % a)
                f.labels.add(nxt)
                a = nxt
                path = []
                continue
            if k in ("call", "jmp"):
                t = canon(i.target & 0xFFFFFF) if i.target is not None else None
                i.ct = t
                if t is not None:
                    entry(t, k + " from %05x" % a)
                else:
                    for x in jumps.get(a, ()):
                        entry(x, "seen from %05x" % a)
                    for x in jtable(i, path):
                        entry(x, "table at %05x" % a)
                    if i.target is None:
                        for p in path[:-1]:  # movea.l table(pc,dn),an
                            if p.pcidx is not None and canon(p.pcidx & 0xFFFFFF):
                                for x in longs(canon(p.pcidx & 0xFFFFFF)):
                                    entry(x, "list at %05x" % a)
                        for p in reversed(path[:-1]):  # lea / move of a table address just before
                            m = re.search(r"0x(8[89ab][0-9a-f]{4})u", " ".join(p.c(ALL)))
                            if m and canon(int(m.group(1), 16)):
                                for x in longs(canon(int(m.group(1), 16))):
                                    entry(x, "list at %05x" % a)
                if k == "jmp":
                    break
                f.labels.add(nxt)
                a = nxt
                path = []
                continue
            break
    return f


def attempt(e):
    try:
        return build(e)
    except (m68k.Unknown, struct.error) as x:
        bad.append("%05x: %s (%s)" % (e, x, entries[e]))
        return None


for a in (0x3F0, 0x832, 0x838, 0xA88, 0x1684, 0x170A):
    entry(a, "vector")
for a, v in jumps.items():
    if a >= 0xFF0000:
        for b in v:
            entry(b, "seen from the main loop")


def run():
    while True:
        while todo:
            e = todo.pop()
            funcs[e] = attempt(e)
        n = len(entries)
        for e in list(funcs):
            if funcs[e]:
                funcs[e] = attempt(e)
        if not todo and len(entries) == n:
            break


# move.l #handler,$FF0002 : the main loop's handlers, set by the game's own code
def handlers():
    n = 0
    for a in range(0x800, 0x18000, 2):
        op = D.u16(a)
        if op in (0x23FC,) and D.u32(a + 6) in (0x00FF0002, 0xFFFF0002):
            c = canon(D.u32(a + 2))
        elif op == 0x21FC and D.u16(a + 6) == 0x0002:
            c = canon(D.u32(a + 2))
        else:
            continue
        if c:
            entry(c, "main loop handler from %05x" % a)
            n += 1
    return n


nh = handlers()
run()
# Addresses the game may still jump to: the starts named by the disassembly, and every code address kept in a table that
# follows the end of other code. Only what decodes to its end is kept, and it brings nothing else in unless it does.
import os


def try_more(c, w):
    global todo
    if c in entries or c in inside:
        return
    old = dict(entries)
    keep = len(bad)
    entries[c] = w
    todo = []
    f = attempt(c)
    if not f or len(bad) != keep or any(i and i.kind == "seq" and i.op == 0 for i in f.b.values()):
        entries.clear()
        entries.update(old)
        todo = []
        del bad[keep:]
        return
    funcs[c] = f
    run()


inside = {a for f in funcs.values() if f for a, i in f.b.items() if i}
ends = {a + i.len for f in funcs.values() if f for a, i in f.b.items() if i and i.kind in ("ret", "bra", "jmp", "rte")}
for l in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "starts.txt")):
    a = int(l, 16)
    if 0x832 <= a < 0x15000 or 0x30000 <= a < 0x31688:
        try_more(a, "named by the disassembly")
for a in range(0x800, 0x20000, 2):
    t = D.u32(a)
    if 0x880832 <= t < 0x895000 and not t & 1 and t - 0x880000 in ends:
        try_more(t - 0x880000, "address kept at %05x" % a)
code = {}
for e, f in funcs.items():
    if f:
        for a, i in f.b.items():
            if i:
                for k in range(a, a + i.len, 2):
                    code[k] = e
if OUT == "-":
    miss = [x for x in sorted(seen) if x < 0x200000 and x not in code]
    print(
        "handlers",
        nh,
        "functions",
        len(entries),
        "bytes",
        2 * len(code),
        "instructions",
        len({a for f in funcs.values() if f for a, i in f.b.items() if i}),
        "seen",
        len(seen),
        "not found",
        len(miss),
        [hex(x) for x in miss][:60],
    )
    print("\n".join(bad[:60]), len(bad))
    ind = sorted(
        {
            (a, D.u16(a))
            for f in funcs.values()
            if f
            for a, i in f.b.items()
            if i and i.kind in ("call", "jmp") and i.ct is None
        }
    )
    print("indirect", len(ind))
    print([(hex(a), hex(o), len(jumps.get(a, ()))) for a, o in ind])
    ram = [
        (hex(a), hex(i.target))
        for f in funcs.values()
        if f
        for a, i in f.b.items()
        if i and i.kind in ("call", "jmp") and i.target is not None and i.ct is None
    ]
    print("to ram", ram[:20])

OK = {e: f for e, f in funcs.items() if f}
polls = set()
POLLS = set()


def poll_loop(f, i):
    if i.pc in POLLS:
        return True
    if i.target is None or i.target > i.pc or i.kind == "dbcc":
        return False
    a, reads = i.target, False
    while a <= i.pc:
        x = f.b.get(a)
        if x is None or x.writes or x.kind in ("call", "bsr", "jmp", "ret", "rte", "dbcc"):
            return False
        t = " ".join(x.c(ALL))
        if re.search(r"A\d (\+|-)?= |D\d (\+|-)= |SET\d+\(D\d, r\).*d [-+] s", t) and not re.search(
            r"^\{ u32 ea = 0x|A\d = 0x[0-9a-f]+u", t
        ):
            return False
        if "d + s" in t or ("d - s" in t and "SET" in t):
            return False
        reads |= x.reads
        a += x.len
    return reads


# ---- which flags matter where
livein = {e: frozenset() for e in OK}
retlive = {e: frozenset() for e in OK}
indret = frozenset()


def flow(f, setret):
    """Flag liveness inside one function; returns {address: flags live after it}."""
    global indret
    after = {}
    before = {}
    order = sorted((a for a in f.b), reverse=True)
    ch = True
    while ch:
        ch = False
        for a in order:
            i = f.b[a]
            if i is None:
                b = livein.get(a, ALL)
                before[a] = b
                continue
            nxt = a + i.len
            k = i.kind

            def L(x):
                return before.get(x, frozenset())

            if k == "seq":
                out = L(nxt)
            elif k in ("bcc", "dbcc"):
                out = L(nxt) | L(i.target)
            elif k == "bra":
                out = L(i.target)
            elif k == "bsr":
                out = livein.get(i.target, ALL)
            elif k in ("call", "jmp"):
                out = livein.get(i.ct, ALL) if i.ct is not None else frozenset()
            elif k == "ret":
                out = retlive[f.e]
            else:
                out = frozenset()
            b = (out - i.sets) | i.uses
            if k in ("bsr", "call", "jmp"):
                b = out
            if after.get(a) != out or before.get(a) != b:
                after[a] = out
                before[a] = b
                ch = True
    if setret:
        for a, i in f.b.items():
            if i is None:
                g = a
                r = retlive[f.e]
            elif i.kind == "bsr":
                g = i.target
                r = before.get(a + i.len, frozenset())
            elif i.kind == "call":
                g = i.ct
                r = before.get(a + i.len, frozenset())
            elif i.kind == "jmp":
                g = i.ct
                r = retlive[f.e]
            else:
                continue
            if g is None:
                indret |= r
            elif g in retlive:
                retlive[g] |= r
    return after, before.get(f.e, frozenset())


def flows():
    ch = True
    while ch:
        ch = False
        s0 = (dict(livein), dict(retlive), indret)
        for e, f in OK.items():
            f.after, livein[e] = flow(f, True)
        for e in OK:
            if not entries[e].startswith(("bsr", "call")):
                retlive[e] |= indret
        ch = s0 != (livein, retlive, indret)


# Functions written by hand in src/style.c and src/hw.c; the translated ones stay beside them as gen_xxxxx.
OWN = {0xE35A, 0xE3B4, 0x135C4, 0x137C0, 0x188EC}


# The original unrolls its copies: up to 128 times the same instruction, or a few of them. As loops again: the PSP's
# instruction cache is small, and a line of it is read from memory for every four or so.
def rolled(o):
    plain = lambda s: s.startswith("  {") and "goto" not in s and "return" not in s and "POLL" not in s
    r, i = [], 0
    while i < len(o):
        best = None
        for p in (1, 2, 3, 4, 6, 8):
            if i + p * 4 > len(o) or not all(plain(s) for s in o[i : i + p]):
                continue
            n = 1
            while o[i + n * p : i + (n + 1) * p] == o[i : i + p]:
                n += 1
            if n >= 4 and n * p >= 8 and (best is None or n * p > best[0] * best[1]):
                best = (n, p)
        if best:
            n, p = best
            r += ["  for (int n_ = 0; n_ < %d; n_++) {" % n] + o[i : i + p] + ["  }"]
            i += n * p
        else:
            r.append(o[i])
            i += 1
    return r


def emit(f):
    o = ["void %s_%05x(void) {" % ("gen" if f.e in OWN else "f", f.e)]
    addrs = sorted(f.b)
    if addrs[0] != f.e:
        o.append("  goto L%05x;" % f.e)
        f.labels.add(f.e)
    for n, a in enumerate(addrs):
        i = f.b[a]
        if a in f.labels:
            o.append(" L%05x:;" % a)
        if i is None:
            o.append("  f_%05x(); return;" % a)
            continue
        base = 0x880000 if a >= 0x832 else 0
        nxt = a + i.len
        ret = "0x%xu" % (base + nxt)
        k = i.kind
        P = "POLL68(0x%05x); " % a if k in ("bcc", "bra") and poll_loop(f, i) else ""
        if P:
            polls.add(a)
        if k == "seq":
            c = i.c(f.after[a])
            if c:
                o.append("  " + " ".join(c))
        elif k == "bcc":
            o.append("  if (%s) { %sgoto L%05x; }" % (i.cond, P, i.target))
        elif k == "bra":
            o.append("  %sgoto L%05x;" % (P, i.target))
        elif k == "dbcc":
            c = "if (!%s) " % i.cond if i.cond != "0" else ""
            o.append(
                "  %s{ u16 c = (u16)D%d - 1; SET16(D%d, c); if (c != 0xffff) goto L%05x; }"
                % (c, i.reg, i.reg, i.target)
                if i.cond != "1"
                else "  ;"
            )
        elif k in ("bsr", "call"):
            t = i.target if k == "bsr" else i.ct
            if t is not None and t in OK:
                o.append("  CALL68(f_%05x, %s);" % (t, ret))
            else:
                e = getattr(i, "jaddr", None)
                o.append(
                    "  { %s CALLDYN(%s, %s); }"
                    % (" ".join(e.pre) if e else "", e.addr if e else "0x%xu" % (0x880000 + t), ret)
                )
        elif k == "jmp":
            if i.ct is not None and i.ct in OK:
                o.append("  f_%05x(); return;" % i.ct)
            else:
                o.append("  { %s call68(%s); return; }" % (" ".join(i.jaddr.pre), i.jaddr.addr))
        elif k == "ret":
            o.append("  RET68();")
        elif k == "rte":
            o.append("  RTE68();")
        if k in ("seq", "bcc", "dbcc", "bsr", "call"):
            if nxt not in f.b:
                o.append('  unported("end", 0x%xu);' % nxt)
            elif n + 1 >= len(addrs) or addrs[n + 1] != nxt:
                o.append("  goto L%05x;" % nxt)
                f.labels.add(nxt)
    return rolled(o) + ["}"]


if OUT != "-":
    flows()
    for f in OK.values():
        emit(f)
    body = {e: emit(OK[e]) for e in sorted(OK)}
    open(OUT + "/gen_own68.h", "w").write(
        "#pragma once\n" + "".join("void gen_%05x(void); void f_%05x(void);\n" % (e, e) for e in sorted(OWN))
    )
    h = ["// Written by tools/gen68.py: the 68000 functions of the game.", "#pragma once", '#include "m68k_rt.h"'] + [
        "void f_%05x(void);" % e for e in sorted(OK)
    ]
    open(OUT + "/m68k_fn.h", "w").write("\n".join(h) + "\n")
    parts = collections.defaultdict(list)
    for e in body:
        parts[e >> 12].append(e)
    for p, es in parts.items():
        t = [
            "// Written by tools/gen68.py: 68000 program 0x%05x-0x%05x." % (p << 12, (p << 12) + 0xFFF),
            '#include "m68k_fn.h"',
            "",
        ]
        for e in es:
            t += ["// 0x%06x (%s)" % (0x880000 + e, entries[e])] + body[e] + [""]
        open("%s/m68k_%02x.c" % (OUT, p), "w").write("\n".join(t))
    t = (
        ['#include "m68k_fn.h"', "const struct Fn68 fn68_table[] = {"]
        + ["  {0x%x, f_%05x}," % (e, e) for e in sorted(OK)]
        + ["};", "const int fn68_count = %d;" % len(OK)]
    )
    open(OUT + "/m68k_table.c", "w").write("\n".join(t) + "\n")
    print("functions", len(OK), "polls", sorted(hex(x) for x in polls))
    print("flags at indirect returns", sorted(indret))
