"""68000 decoder that writes C: every instruction becomes a few C statements on the machine state of src/m68k.h.

Flags: fx, fc, fv are 0/1; fn is negative when N is set; fz is zero when Z is set."""

import struct

ALL = frozenset("XNZVC")
NZVC = frozenset("NZVC")
CC = [
    "1",
    "0",
    "(!fc && fz)",
    "(fc || !fz)",
    "!fc",
    "fc",
    "fz",
    "!fz",
    "!fv",
    "fv",
    "(fn >= 0)",
    "(fn < 0)",
    "((fn < 0) == fv)",
    "((fn < 0) != fv)",
    "(fz && (fn < 0) == fv)",
    "(!fz || (fn < 0) != fv)",
]
CCUSE = ["", "", "CZ", "CZ", "C", "C", "Z", "Z", "V", "V", "N", "N", "NV", "NV", "NZV", "NZV"]
SZ = {1: "8", 2: "16", 4: "32"}


class Unknown(Exception):
    pass


class I:
    """One instruction: what follows it and the C for it (a function of the flags that matter afterwards)."""

    def __init__(s, pc):
        s.pc = pc
        s.len = 2
        s.kind = "seq"
        s.target = None
        s.sets = frozenset()
        s.uses = frozenset()
        s.c = None
        s.reads = False
        s.writes = False
        s.pcidx = None


class Dec:
    def __init__(s, rom, base=0x880000):
        s.rom, s.base = rom, base

    def u16(s, o):
        return struct.unpack_from(">H", s.rom, o)[0]

    def u32(s, o):
        return struct.unpack_from(">I", s.rom, o)[0]

    def fetch(s, i, n=2):
        o = i.pc + i.len
        i.len += n
        return s.u16(o) if n == 2 else s.u32(o)

    # ---- effective addresses: returns an object with .pre (statements), .rd(), .wr(v)
    def ea(s, i, mode, reg, size, tag=""):
        class E:
            pass

        e = E()
        e.pre = []
        e.post = []
        e.addr = None
        e.reg = None
        e.imm = None
        e.const = None
        S = SZ[size]
        if mode == 0:
            e.reg = "D%d" % reg
        elif mode == 1:
            e.reg = "A%d" % reg
        else:
            t = "ea" + tag
            step = 2 if size == 1 and reg == 7 else size
            if mode == 2:
                e.addr = t
                e.pre.append("u32 %s = A%d;" % (t, reg))
            elif mode == 3:
                e.addr = t
                e.pre.append("u32 %s = A%d; A%d += %d;" % (t, reg, reg, step))
            elif mode == 4:
                e.addr = t
                e.pre.append("u32 %s = A%d -= %d;" % (t, reg, step))
            elif mode == 5:
                d = s.fetch(i)
                d -= (d & 0x8000) << 1
                e.addr = t
                e.pre.append("u32 %s = A%d + (%d);" % (t, reg, d))
            elif mode == 6:
                e.addr = t
                e.pre.append("u32 %s = A%d + %s;" % (t, reg, s.index(s.fetch(i))))
            elif mode == 7 and reg == 0:
                d = s.fetch(i)
                e.const = d | (0xFFFF0000 if d & 0x8000 else 0)
            elif mode == 7 and reg == 1:
                e.const = s.fetch(i, 4)
            elif mode == 7 and reg == 2:
                o = i.pc + i.len
                d = s.fetch(i)
                d -= (d & 0x8000) << 1
                e.const = (s.base + o + d) & 0xFFFFFFFF
            elif mode == 7 and reg == 3:
                o = i.pc + i.len
                x = s.fetch(i)
                e.addr = t
                e.pcidx = i.pcidx = s.base + o + ((x & 255) - ((x & 128) << 1))
                e.pre.append("u32 %s = 0x%xu + %s;" % (t, s.base + o, s.index(x)))
            elif mode == 7 and reg == 4:
                v = s.fetch(i, 4 if size == 4 else 2)
                e.imm = v & ((1 << 8 * size) - 1)
            else:
                raise Unknown("ea %d %d" % (mode, reg))
            if e.const is not None:
                e.addr = "0x%xu" % (e.const & 0xFFFFFF)

        def rd():
            if e.imm is not None:
                return "0x%xu" % e.imm
            if e.reg:
                return e.reg if size == 4 else "(u%s)%s" % (S, e.reg)
            i.reads = True
            if e.const is not None:
                return "k%s(%s)" % (S, e.addr)
            return "r%s(%s)" % (S, e.addr)

        def wr(v):
            if e.reg:
                if e.reg[0] == "A":
                    return "%s = %s;" % (e.reg, v if size == 4 else "(u32)(s32)(s16)(%s)" % v)
                return "%s = %s;" % (e.reg, v) if size == 4 else "SET%s(%s, %s);" % (S, e.reg, v)
            i.writes = True
            if e.const is not None:
                return "j%s(%s, %s);" % (S, e.addr, v)
            return "w%s(%s, %s);" % (S, e.addr, v)

        e.rd, e.wr = rd, wr
        return e

    def index(s, x):
        r = "%s%d" % ("A" if x & 0x8000 else "D", x >> 12 & 7)
        d = (x & 255) - ((x & 128) << 1)
        return "(u32)(%s + (%d))" % ("(s32)" + r if x & 0x800 else "(s32)(s16)" + r, d)

    # ---- flags for logic results and arithmetic
    @staticmethod
    def nz(size, live, v="r"):
        o = []
        cast = {1: "(s8)", 2: "(s16)", 4: "(s32)"}[size]
        if "N" in live:
            o.append("fn = %s%s;" % (cast, v))
        if "Z" in live:
            o.append("fz = %s;" % (v if size == 4 else "(u%s)%s" % (SZ[size], v)))
        return o

    def logic(s, size, live, v="r"):
        o = s.nz(size, live, v)
        if "V" in live:
            o.append("fv = 0;")
        if "C" in live:
            o.append("fc = 0;")
        return o

    def arith(s, op, size, live, x=False):
        """d op s -> r; op '+' or '-'. s and d are full u32 temporaries holding zero extended operands."""
        u, bit = "u" + SZ[size], 8 * size - 1
        o = ["%s r = (%s)(d %s s%s);" % (u, u, op, " %s fx" % op if x else "")]
        c = "((s & d) | ((s | d) & ~(u32)r))" if op == "+" else "((s & ~d) | ((s | ~d) & (u32)r))"
        if "V" in live:
            o.append("u8 v_ = %s >> %d & 1;" % ("((s ^ r) & (d ^ r))" if op == "+" else "((s ^ d) & (d ^ r))", bit))
        if "C" in live or "X" in live:
            if x:
                o.append("u8 c_ = %s >> %d & 1;" % (c, bit))
            elif op == "+":
                o.append("u8 c_ = r < (%s)s;" % u)
            else:
                o.append("u8 c_ = (%s)d < (%s)s;" % (u, u))
        if "N" in live:
            o.append("fn = (s%s)r;" % SZ[size])
        if "Z" in live:
            o.append("fz = r;" if not x else "fz |= r;")
        if "V" in live:
            o.append("fv = v_;")
        if "C" in live:
            o.append("fc = c_;")
        if "X" in live:
            o.append("fx = c_;")
        return o

    def decode(s, pc):
        i = I(pc)
        op = s.u16(pc)
        top = op >> 12
        i.op = op
        getattr(s, "g%X" % top)(i, op)
        if i.c is None:
            raise Unknown("opcode %04x at %06x" % (op, pc))
        return i

    # ---- 0: immediates, bit operations, movep
    def g0(s, i, op):
        mode, reg, sz = op >> 3 & 7, op & 7, op >> 6 & 3
        if op & 0x100 and mode == 1:  # movep
            d = s.fetch(i)
            d -= (d & 0x8000) << 1
            dn = op >> 9 & 7
            k = op >> 6 & 3
            n = 4 if k & 1 else 2
            i.reads = i.writes = True
            if k & 2:
                i.c = (
                    lambda live: ["{ u32 ea = A%d + (%d);" % (reg, d)]
                    + ["w8(ea + %d, D%d >> %d);" % (2 * j, dn, 8 * (n - 1 - j)) for j in range(n)]
                    + ["}"]
                )
            else:
                e = " | ".join("(u32)r8(ea + %d) << %d" % (2 * j, 8 * (n - 1 - j)) for j in range(n))
                i.c = lambda live: [
                    "{ u32 ea = A%d + (%d); %s }"
                    % (reg, d, "D%d = %s;" % (dn, e) if n == 4 else "SET16(D%d, %s);" % (dn, e))
                ]
            return
        if op & 0x100 or (op & 0xF00) == 0x800:  # bit ops
            if op & 0x100:
                bn = "D%d" % (op >> 9 & 7)
            else:
                bn = str(s.fetch(i) & 255)
            size = 4 if mode == 0 else 1
            e = s.ea(i, mode, reg, size)
            k = op >> 6 & 3
            i.sets = frozenset("Z")
            m = "(1u << ((%s) & %d))" % (bn, 31 if mode == 0 else 7)
            rv = e.rd()
            w = {1: "v ^ m", 2: "v & ~m", 3: "v | m"}.get(k)
            wr = e.wr(w) if k else None

            def c(live):
                o = ["{"] + e.pre + ["u32 m = %s, v = %s;" % (m, rv)]
                if "Z" in live:
                    o.append("fz = v & m;")
                if k:
                    o.append(wr)
                return o + ["}"]

            i.c = c
            return
        k = op >> 9 & 7
        if op & 0xFF == 0x3C or op & 0xFF == 0x7C:  # to ccr / sr
            v = s.fetch(i)
            o_ = {0: "|", 1: "&", 5: "^"}[k]
            i.sets = i.uses = ALL
            if op & 0x40:
                i.c = lambda live: ["set_sr(get_sr() %s 0x%x);" % (o_, v)]
            else:
                i.c = lambda live: ["set_ccr(get_sr() %s 0x%x);" % (o_, v & 255 if k != 1 else v & 255)]
            return
        if sz == 3:
            raise Unknown("op %04x" % op)
        size = 1 << sz
        v = s.fetch(i, 4 if size == 4 else 2) & ((1 << 8 * size) - 1)
        e = s.ea(i, mode, reg, size)
        rv = e.rd()
        if k in (0, 1, 5):
            wr = e.wr("r")
            i.sets = NZVC
            o_ = {0: "|", 1: "&", 5: "^"}[k]
            i.c = (
                lambda live: ["{"]
                + e.pre
                + ["u%s r = %s %s 0x%xu;" % (SZ[size], rv, o_, v)]
                + s.logic(size, live)
                + [wr, "}"]
            )
        elif k in (2, 3):
            wr = e.wr("r")
            i.sets = ALL
            i.c = (
                lambda live: ["{"]
                + e.pre
                + ["u32 s = 0x%xu, d = %s;" % (v, rv)]
                + s.arith("-" if k == 2 else "+", size, live)
                + [wr, "}"]
            )
        elif k == 6:
            i.sets = NZVC
            i.c = lambda live: ["{"] + e.pre + ["u32 s = 0x%xu, d = %s;" % (v, rv)] + s.arith("-", size, live) + ["}"]
        else:
            raise Unknown("op %04x" % op)

    # ---- moves
    def mv(s, i, op, size):
        a = s.ea(i, op >> 3 & 7, op & 7, size)
        b = s.ea(i, op >> 6 & 7, op >> 9 & 7, size, "d")
        rv = a.rd()
        wr = b.wr("r")
        if op >> 6 & 7 == 1:
            i.c = lambda live: ["{"] + a.pre + ["u%s r = %s;" % (SZ[size], rv), wr, "}"]
            return
        i.sets = NZVC
        i.c = lambda live: ["{"] + a.pre + ["u%s r = %s;" % (SZ[size], rv)] + b.pre + s.logic(size, live) + [wr, "}"]

    def g1(s, i, op):
        s.mv(i, op, 1)

    def g2(s, i, op):
        s.mv(i, op, 4)

    def g3(s, i, op):
        s.mv(i, op, 2)

    def g4(s, i, op):
        mode, reg, sz = op >> 3 & 7, op & 7, op >> 6 & 3
        if op == 0x4E71:
            i.c = lambda live: []
            return
        if op == 0x4E75:
            i.kind = "ret"
            i.c = lambda live: []
            return
        if op == 0x4E73:
            i.kind = "rte"
            i.c = lambda live: []
            i.sets = ALL
            return
        if op == 0x4E72:
            v = s.fetch(i)
            i.kind = "seq"
            i.sets = ALL
            i.reads = i.writes = True
            i.c = lambda live: ["m68k_stop(0x%x);" % v]
            return
        if op == 0x4E70:
            i.c = lambda live: ["m68k_reset();"]
            return
        if op == 0x4E77:
            raise Unknown("rtr")
        if op & 0xFFF0 == 0x4E40:
            raise Unknown("trap")
        if op & 0xFFF8 == 0x4E50:
            d = s.fetch(i)
            d -= (d & 0x8000) << 1
            i.writes = True
            i.c = lambda live: ["A7 -= 4; w32(A7, A%d); A%d = A7; A7 += %d;" % (reg, reg, d)]
            return
        if op & 0xFFF8 == 0x4E58:
            i.reads = True
            i.c = lambda live: ["A7 = A%d; A%d = r32(A7); A7 += 4;" % (reg, reg)]
            return
        if op & 0xFFF0 == 0x4E60:
            i.c = lambda live: ["usp = A%d;" % reg if not op & 8 else "A%d = usp;" % reg]
            return
        if op & 0xFF80 == 0x4E80 or op & 0x1C0 == 0x1C0 or op & 0xFFC0 == 0x4840 and mode:
            if mode in (0, 1, 3, 4) or mode == 7 and reg > 3:
                raise Unknown("address mode")
        if op & 0xFF80 == 0x4E80:  # jsr / jmp
            e = s.ea(i, mode, reg, 4)
            i.kind = "jmp" if op & 0x40 else "call"
            i.target = e.const
            i.jaddr = e
            i.c = lambda live: []
            return
        if op & 0x1C0 == 0x1C0:
            e = s.ea(i, mode, reg, 4)
            dn = op >> 9 & 7
            i.c = lambda live: ["{"] + e.pre + ["A%d = %s; }" % (dn, e.addr if e.const is None else "0x%xu" % e.const)]
            return
        if op & 0x1C0 == 0x180:
            raise Unknown("chk")
        if op & 0xFFF8 == 0x4840:
            i.sets = NZVC
            i.c = lambda live: ["{ u32 r = D%d = D%d >> 16 | D%d << 16;" % (reg, reg, reg)] + s.logic(4, live) + ["}"]
            return
        if op & 0xFFC0 == 0x4840:
            e = s.ea(i, mode, reg, 4)
            i.writes = True
            i.c = (
                lambda live: ["{"]
                + e.pre
                + ["A7 -= 4; w32(A7, %s); }" % (e.addr if e.const is None else "0x%xu" % e.const)]
            )
            return
        if op & 0xFFB8 == 0x4880:
            i.sets = NZVC
            if op & 0x40:
                i.c = lambda live: ["{ u32 r = D%d = (u32)(s32)(s16)D%d;" % (reg, reg)] + s.logic(4, live) + ["}"]
            else:
                i.c = (
                    lambda live: ["{ u16 r = (u16)(s16)(s8)D%d; SET16(D%d, r);" % (reg, reg)] + s.logic(2, live) + ["}"]
                )
            return
        if op & 0xFB80 == 0x4880:  # movem
            mask = s.fetch(i)
            size = 4 if op & 0x40 else 2
            S = SZ[size]
            regs = ["D%d" % k for k in range(8)] + ["A%d" % k for k in range(8)]
            if op & 0x400:
                i.reads = True
                if mode == 3:
                    base, pre = "A%d" % reg, []
                else:
                    e = s.ea(i, mode, reg, size)
                    base, pre = e.addr, e.pre
                lst = [regs[k] for k in range(16) if mask >> k & 1]

                def c(live):
                    o = ["{"] + pre + ["u32 p = %s;" % base]
                    for k, r in enumerate(lst):
                        o.append(
                            "%s = %s;"
                            % (r, "r32(p + %d)" % (4 * k) if size == 4 else "(u32)(s32)(s16)r16(p + %d)" % (2 * k))
                        )
                    if mode == 3:
                        o.append("A%d = p + %d;" % (reg, size * len(lst)))
                    return o + ["}"]

            else:
                i.writes = True
                if mode == 4:
                    lst = [regs[15 - k] for k in range(16) if mask >> k & 1]

                    def c(live):
                        o = ["{ u32 p = A%d;" % reg]
                        for k, r in enumerate(lst):
                            o.append("w%s(p - %d, %s);" % (S, size * (k + 1), r))
                        return o + ["A%d = p - %d; }" % (reg, size * len(lst))]

                else:
                    e = s.ea(i, mode, reg, size)
                    lst = [regs[k] for k in range(16) if mask >> k & 1]

                    def c(live):
                        o = ["{"] + e.pre + ["u32 p = %s;" % e.addr]
                        for k, r in enumerate(lst):
                            o.append("w%s(p + %d, %s);" % (S, size * k, r))
                        return o + ["}"]

            i.c = c
            return
        if op & 0xFFC0 == 0x40C0:
            e = s.ea(i, mode, reg, 2)
            wr = e.wr("get_sr()")
            i.uses = ALL
            i.c = lambda live: ["{"] + e.pre + [wr, "}"]
            return
        if op & 0xFFC0 in (0x44C0, 0x46C0):
            e = s.ea(i, mode, reg, 2)
            rv = e.rd()
            i.sets = ALL
            i.c = lambda live: ["{"] + e.pre + ["set_%s(%s); }" % ("sr" if op & 0x200 else "ccr", rv)]
            return
        if op & 0xFFC0 == 0x4AC0:
            e = s.ea(i, mode, reg, 1)
            rv = e.rd()
            wr = e.wr("r | 0x80")
            i.sets = NZVC
            i.c = lambda live: ["{"] + e.pre + ["u8 r = %s;" % rv] + s.logic(1, live) + [wr, "}"]
            return
        if op & 0xFFC0 == 0x4800:
            raise Unknown("nbcd")
        if sz == 3:
            raise Unknown("op %04x" % op)
        size = 1 << sz
        e = s.ea(i, mode, reg, size)
        k = op >> 9 & 7
        if k == 5:
            rv = e.rd()
            i.sets = NZVC
            i.c = lambda live: ["{"] + e.pre + ["u%s r = %s;" % (SZ[size], rv)] + s.logic(size, live) + ["}"]
        elif k == 1:
            wr = e.wr("0")
            i.sets = NZVC
            i.c = (
                lambda live: ["{"]
                + e.pre
                + [x for f, x in (("N", "fn = 0;"), ("Z", "fz = 0;"), ("V", "fv = 0;"), ("C", "fc = 0;")) if f in live]
                + [wr, "}"]
            )
        elif k == 3:
            rv = e.rd()
            wr = e.wr("r")
            i.sets = NZVC
            i.c = lambda live: ["{"] + e.pre + ["u%s r = ~%s;" % (SZ[size], rv)] + s.logic(size, live) + [wr, "}"]
        elif k == 2:
            rv = e.rd()
            wr = e.wr("r")
            i.sets = ALL
            i.c = lambda live: ["{"] + e.pre + ["u32 d = 0, s = %s;" % rv] + s.arith("-", size, live) + [wr, "}"]
        elif k == 0:
            rv = e.rd()
            wr = e.wr("r")
            i.sets = ALL
            i.uses = frozenset("XZ")
            i.c = lambda live: ["{"] + e.pre + ["u32 d = 0, s = %s;" % rv] + s.arith("-", size, live, True) + [wr, "}"]
        else:
            raise Unknown("op %04x" % op)

    def g5(s, i, op):
        mode, reg, sz = op >> 3 & 7, op & 7, op >> 6 & 3
        if sz == 3:
            cc = op >> 8 & 15
            i.uses = frozenset(CCUSE[cc])
            if mode == 1:
                o = i.pc + i.len
                d = s.fetch(i)
                d -= (d & 0x8000) << 1
                i.kind = "dbcc"
                i.target = o + d
                i.cond = CC[cc]
                i.reg = reg
                i.c = lambda live: []
                return
            e = s.ea(i, mode, reg, 1)
            wr = e.wr("%s ? 0xff : 0" % CC[cc])
            i.c = lambda live: ["{"] + e.pre + [wr, "}"]
            return
        q = (op >> 9 & 7) or 8
        o_ = "-" if op & 0x100 else "+"
        if mode == 1:
            i.c = lambda live: ["A%d %s= %d;" % (reg, o_, q)]
            return
        size = 1 << sz
        e = s.ea(i, mode, reg, size)
        rv = e.rd()
        wr = e.wr("r")
        i.sets = ALL
        i.c = lambda live: ["{"] + e.pre + ["u32 s = %d, d = %s;" % (q, rv)] + s.arith(o_, size, live) + [wr, "}"]

    def g6(s, i, op):
        cc = op >> 8 & 15
        o = i.pc + 2
        d = op & 255
        d -= (d & 128) << 1
        if d == 0:
            d = s.fetch(i)
            d -= (d & 0x8000) << 1
        i.target = o + d
        i.c = lambda live: []
        i.kind = "bra" if cc == 0 else "bsr" if cc == 1 else "bcc"
        if cc > 1:
            i.cond = CC[cc]
            i.uses = frozenset(CCUSE[cc])

    def g7(s, i, op):
        v = op & 255
        v -= (v & 128) << 1
        i.sets = NZVC
        i.c = lambda live: ["{ u32 r = D%d = 0x%xu;" % (op >> 9 & 7, v & 0xFFFFFFFF)] + s.logic(4, live) + ["}"]

    def alu(s, i, op, kind):
        dn, om, mode, reg = op >> 9 & 7, op >> 6 & 7, op >> 3 & 7, op & 7
        size = 1 << (om & 3)
        if kind in "+-":
            if om & 3 == 3:
                size = 4 if om & 4 else 2
                e = s.ea(i, mode, reg, size)
                rv = e.rd()
                i.c = (
                    lambda live: ["{"]
                    + e.pre
                    + ["A%d %s= %s; }" % (dn, kind, rv if size == 4 else "(u32)(s32)(s16)%s" % rv)]
                )
                return
            if om & 4 and mode < 2:
                i.uses = frozenset("XZ")
                i.sets = ALL
                if mode == 0:
                    a, b = s.ea(i, 0, reg, size), s.ea(i, 0, dn, size, "d")
                else:
                    a, b = s.ea(i, 4, reg, size), s.ea(i, 4, dn, size, "d")
                ra, rb, wr = a.rd(), b.rd(), b.wr("r")
                i.c = (
                    lambda live: ["{"]
                    + a.pre
                    + ["u32 s = %s;" % ra]
                    + b.pre
                    + ["u32 d = %s;" % rb]
                    + s.arith(kind, size, live, True)
                    + [wr, "}"]
                )
                return
        e = s.ea(i, mode, reg, size)
        D = s.ea(i, 0, dn, size)
        rv = e.rd()
        tomem = om & 4
        wr = e.wr("r") if tomem else D.wr("r")
        if kind in "+-":
            i.sets = ALL
            i.c = (
                lambda live: ["{"]
                + e.pre
                + ["u32 s = %s, d = %s;" % ((D.rd(), rv) if tomem else (rv, D.rd()))]
                + s.arith(kind, size, live)
                + [wr, "}"]
            )
        else:
            i.sets = NZVC
            i.c = (
                lambda live: ["{"]
                + e.pre
                + ["u%s r = %s %s %s;" % (SZ[size], rv, kind, D.rd())]
                + s.logic(size, live)
                + [wr, "}"]
            )

    def bcd(s, i, op, sub):
        dn, mode, reg = op >> 9 & 7, op >> 3 & 1, op & 7
        a, b = (s.ea(i, 4, reg, 1), s.ea(i, 4, dn, 1, "d")) if mode else (s.ea(i, 0, reg, 1), s.ea(i, 0, dn, 1, "d"))
        i.uses = frozenset("XZ")
        i.sets = ALL
        ra, rb = a.rd(), b.rd()
        wr = b.wr("r")
        i.c = (
            lambda live: ["{"]
            + a.pre
            + ["u32 s = %s;" % ra]
            + b.pre
            + ["u32 d = %s; u8 r = %s(s, d);" % (rb, "m68k_sbcd" if sub else "m68k_abcd"), wr, "}"]
        )

    def g8(s, i, op):
        om = op >> 6 & 7
        if om in (3, 7):
            e = s.ea(i, op >> 3 & 7, op & 7, 2)
            rv = e.rd()
            i.sets = NZVC
            dn = op >> 9 & 7
            i.c = lambda live: ["{"] + e.pre + ["D%d = m68k_div%s(D%d, %s); }" % (dn, "s" if om == 7 else "u", dn, rv)]
            return
        if op & 0x1F0 == 0x100:
            s.bcd(i, op, True)
            return
        s.alu(i, op, "|")

    def g9(s, i, op):
        s.alu(i, op, "-")

    def gD(s, i, op):
        s.alu(i, op, "+")

    def gB(s, i, op):
        dn, om, mode, reg = op >> 9 & 7, op >> 6 & 7, op >> 3 & 7, op & 7
        i.sets = NZVC
        if om & 3 == 3:
            size = 4 if om & 4 else 2
            e = s.ea(i, mode, reg, size)
            rv = e.rd()
            i.c = (
                lambda live: ["{"]
                + e.pre
                + ["u32 s = %s, d = A%d;" % (rv if size == 4 else "(u32)(s32)(s16)%s" % rv, dn)]
                + s.arith("-", 4, live)
                + ["}"]
            )
            return
        size = 1 << (om & 3)
        if om & 4 and mode == 1:
            a, b = s.ea(i, 3, reg, size), s.ea(i, 3, dn, size, "d")
            ra, rb = a.rd(), b.rd()
            i.c = (
                lambda live: ["{"]
                + a.pre
                + ["u32 s = %s;" % ra]
                + b.pre
                + ["u32 d = %s;" % rb]
                + s.arith("-", size, live)
                + ["}"]
            )
            return
        if om & 4:
            s.alu(i, op, "^")
            return
        e = s.ea(i, mode, reg, size)
        rv = e.rd()
        D = s.ea(i, 0, dn, size).rd()
        i.c = lambda live: ["{"] + e.pre + ["u32 s = %s, d = %s;" % (rv, D)] + s.arith("-", size, live) + ["}"]

    def gC(s, i, op):
        om, dn = op >> 6 & 7, op >> 9 & 7
        if om in (3, 7):
            e = s.ea(i, op >> 3 & 7, op & 7, 2)
            rv = e.rd()
            i.sets = NZVC
            m = "(u32)((s32)(s16)D%d * (s16)%s)" % (dn, rv) if om == 7 else "(u32)(u16)D%d * %s" % (dn, rv)
            i.c = lambda live: ["{"] + e.pre + ["u32 r = %s;" % m] + s.logic(4, live) + ["D%d = r; }" % dn]
            return
        if op & 0x1F0 == 0x100:
            s.bcd(i, op, False)
            return
        if op & 0x130 == 0x100 and op & 0xC8:
            a, b = {0x40: ("D%d", "D%d"), 0x48: ("A%d", "A%d"), 0x88: ("D%d", "A%d")}[op & 0xF8]
            a, b = a % dn, b % (op & 7)
            i.c = lambda live: ["{ u32 t = %s; %s = %s; %s = t; }" % (a, a, b, b)]
            return
        s.alu(i, op, "&")

    def gE(s, i, op):
        sz = op >> 6 & 3
        left = op & 0x100
        if sz == 3:
            k = op >> 9 & 3
            size = 2
            e = s.ea(i, op >> 3 & 7, op & 7, 2)
            rv = e.rd()
            wr = e.wr("r")
            cnt = "1"
            pre = e.pre
        else:
            k = op >> 3 & 3
            size = 1 << sz
            e = s.ea(i, 0, op & 7, size)
            rv = e.rd()
            wr = e.wr("r")
            pre = []
            cnt = "(D%d & 63)" % (op >> 9 & 7) if op & 0x20 else str(op >> 9 & 7 or 8)
        i.sets = NZVC if k == 3 else ALL
        var = not cnt.isdigit()
        if k == 2 or (var and k != 3):
            i.uses = frozenset("X")
        S, n = SZ[size], 8 * size
        u = "u" + S
        name = (
            "asl" if left else "asr",
            "lsl" if left else "lsr",
            "roxl" if left else "roxr",
            "rol" if left else "ror",
        )[k]

        def c(live):
            o = ["{"] + pre
            if var or k == 2 or sz == 3 and k == 2:
                return o + ["%s r = m68k_%s%s(%s, %s);" % (u, name, S, rv, cnt), wr, "}"]
            q = int(cnt)
            o.append("%s d = %s;" % (u, rv))
            if name in ("asl", "lsl"):
                o.append("%s r = (%s)((u32)d << %d);" % (u, u, q))
                cy = "d >> %d & 1" % (n - q)
            elif name == "lsr":
                o.append("%s r = d >> %d;" % (u, q))
                cy = "d >> %d & 1" % (q - 1)
            elif name == "asr":
                o.append("%s r = (%s)((s%s)d >> %d);" % (u, u, S, min(q, n - 1)))
                cy = "(s%s)d >> %d & 1" % (S, min(q - 1, n - 1))
            elif name == "rol":
                o.append(
                    "%s r = (%s)((u32)d << %d | (u32)d >> %d);" % (u, u, q % n, n - q % n) if q % n else "%s r = d;" % u
                )
                cy = "r & 1"
            else:
                o.append(
                    "%s r = (%s)((u32)d >> %d | (u32)d << %d);" % (u, u, q % n, n - q % n) if q % n else "%s r = d;" % u
                )
                cy = "r >> %d & 1" % (n - 1)
            o += s.nz(size, live)
            if "V" in live:
                if name == "asl":
                    m = ((1 << (q + 1)) - 1) << (n - 1 - q) if q < n else (1 << n) - 1
                    o.append(
                        "{ u32 t = d & 0x%xu; fv = t != 0 && t != 0x%xu; }" % (m & ((1 << n) - 1), m & ((1 << n) - 1))
                    )
                else:
                    o.append("fv = 0;")
            if "C" in live or ("X" in live and k != 3):
                o.append(
                    "{ u8 c_ = %s;%s%s }"
                    % (cy, " fc = c_;" if "C" in live else "", " fx = c_;" if "X" in live and k != 3 else "")
                )
            return o + [wr, "}"]

        i.c = c

    def gA(s, i, op):
        raise Unknown("line A")

    def gF(s, i, op):
        raise Unknown("line F")
