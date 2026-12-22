"""SH-2 decoder that writes C. Registers are locals (r0..r15, t, pr, gbr, mach, macl) kept in step with the CPU's record at calls."""

import struct


class Unknown(Exception):
    pass


class I:
    def __init__(s, pc):
        s.pc = pc
        s.len = 2
        s.kind = "seq"
        s.target = None
        s.c = []
        s.rd = set()
        s.wr = set()
        s.reads = s.writes = False
        s.slot = None
        s.reg = None
        s.lit = None
        s.delay = False
        s.cond = None


def sx(v, n):
    return v - ((v & 1 << n - 1) << 1)


class Dec:
    """img: bytes of the SDRAM program (address 0x06000000)."""

    def __init__(s, img):
        s.img = img

    def u16(s, a):
        return struct.unpack_from(">H", s.img, a)[0]

    def u32(s, a):
        return struct.unpack_from(">I", s.img, a)[0]

    def decode(s, pc):
        op = s.u16(pc)
        i = I(pc)
        i.op = op
        n, m, d = op >> 8 & 15, op >> 4 & 15, op & 15
        N, M = "r%d" % n, "r%d" % m
        top = op >> 12

        def S(c, rd=(), wr=(), R=False, W=False):
            i.c = [c] if isinstance(c, str) else c
            i.rd = set(rd)
            i.wr = set(wr)
            i.reads = R
            i.writes = W

        def B(kind, target=None, reg=None, delay=True, cond=None, rd=(), wr=()):
            i.kind = kind
            i.target = target
            i.reg = reg
            i.delay = delay
            i.cond = cond
            i.rd = set(rd)
            i.wr = set(wr)

        if top == 0:
            if d == 2:
                src = {0: "SR", 1: "gbr", 2: "vbr"}.get(m)
                if src == "SR":
                    S("%s = GET_SR();" % N, {"t"}, {N})
                elif src:
                    S("%s = %s;" % (N, src if src != "vbr" else "s->vbr"), {src} - {"vbr"}, {N})
            elif d == 3 and m == 0:
                B("bsrf", reg=N, rd={N}, wr={"pr"})
            elif d == 3 and m == 2:
                B("braf", reg=N, rd={N})
            elif d in (4, 5, 6):
                z = {4: "8", 5: "16", 6: "32"}[d]
                S("W%s(%s + r0, %s);" % (z, N, M), {N, M, "r0"}, W=True)
            elif d == 7:
                S("macl = %s * %s;" % (N, M), {N, M}, {"macl"})
            elif op == 0x0008:
                S("t = 0;", (), {"t"})
            elif op == 0x0018:
                S("t = 1;", (), {"t"})
            elif op == 0x0028:
                S("mach = macl = 0;", (), {"mach", "macl"})
            elif op == 0x0009:
                S([])
            elif op == 0x0019:
                S("s->sr &= ~0x301; t = 0;", (), {"t"})
            elif d == 9 and m == 2:
                S("%s = t;" % N, {"t"}, {N})
            elif d == 10:
                src = {0: "mach", 1: "macl", 2: "pr"}.get(m)
                if src:
                    S("%s = %s;" % (N, src), {src}, {N})
            elif op == 0x000B:
                B("rts", rd={"pr"})
            elif op == 0x001B:
                S("SLEEP();")
            elif op == 0x002B:
                B("rte", rd={"r15"}, wr={"r15", "t"})
            elif d in (12, 13, 14):
                z = {12: "(u32)(s32)(s8)R8", 13: "(u32)(s32)(s16)R16", 14: "R32"}[d]
                S("%s = %s(%s + r0);" % (N, z, M), {M, "r0"}, {N}, R=True)
            elif d == 15:
                S("MACL(%s, %s);" % (N, M), {N, M, "mach", "macl"}, {N, M, "mach", "macl"}, R=True)
        elif top == 1:
            S("W32(%s + %d, %s);" % (N, d * 4, M), {N, M}, W=True)
        elif top == 2:
            if d < 3:
                S("W%s(%s, %s);" % (("8", "16", "32")[d], N, M), {N, M}, W=True)
            elif 4 <= d <= 6:
                k = 1 << d - 4
                S("{ u32 v = %s; %s -= %d; W%d(%s, v); }" % (M, N, k, 8 * k, N), {N, M}, {N}, W=True)
            elif d == 7:
                S(
                    "s->sr = (s->sr & ~0x300) | (%s >> 31) << 8 | (%s >> 31) << 9; t = (%s ^ %s) >> 31;" % (N, M, N, M),
                    {N, M},
                    {"t"},
                )
            elif d == 8:
                S("t = (%s & %s) == 0;" % (N, M) if n != m else "t = %s == 0;" % N, {N, M}, {"t"})
            elif d == 9:
                S("%s &= %s;" % (N, M), {N, M}, {N})
            elif d == 10:
                S("%s ^= %s;" % (N, M), {N, M}, {N})
            elif d == 11:
                S("%s |= %s;" % (N, M), {N, M}, {N})
            elif d == 12:
                S(
                    "{ u32 v = %s ^ %s; t = !(v >> 24) || !(v >> 16 & 255) || !(v >> 8 & 255) || !(v & 255); }"
                    % (N, M),
                    {N, M},
                    {"t"},
                )
            elif d == 13:
                S("%s = %s << 16 | %s >> 16;" % (N, M, N), {N, M}, {N})
            elif d == 14:
                S("macl = (u32)(u16)%s * (u16)%s;" % (N, M), {N, M}, {"macl"})
            elif d == 15:
                S("macl = (u32)((s32)(s16)%s * (s16)%s);" % (N, M), {N, M}, {"macl"})
        elif top == 3:
            a, b = N, M
            if d == 0:
                S("t = %s == %s;" % (a, b), {N, M}, {"t"})
            elif d == 2:
                S("t = %s >= %s;" % (a, b), {N, M}, {"t"})
            elif d == 3:
                S("t = (s32)%s >= (s32)%s;" % (a, b), {N, M}, {"t"})
            elif d == 4:
                S("DIV1(%s, %s);" % (N, M), {N, M, "t"}, {N, "t"})
            elif d == 5:
                S("{ u64 v = (u64)%s * %s; mach = v >> 32; macl = (u32)v; }" % (a, b), {N, M}, {"mach", "macl"})
            elif d == 6:
                S("t = %s > %s;" % (a, b), {N, M}, {"t"})
            elif d == 7:
                S("t = (s32)%s > (s32)%s;" % (a, b), {N, M}, {"t"})
            elif d == 8:
                S("%s -= %s;" % (a, b), {N, M}, {N})
            elif d == 10:
                S("{ u64 v = (u64)%s - %s - t; %s = (u32)v; t = v >> 32 & 1; }" % (a, b, N), {N, M, "t"}, {N, "t"})
            elif d == 11:
                S("{ s64 v = (s64)(s32)%s - (s32)%s; %s = (u32)v; t = v != (s32)v; }" % (a, b, N), {N, M}, {N, "t"})
            elif d == 12:
                S("%s += %s;" % (a, b), {N, M}, {N})
            elif d == 13:
                S(
                    "{ s64 v = (s64)(s32)%s * (s32)%s; mach = (u32)((u64)v >> 32); macl = (u32)v; }" % (a, b),
                    {N, M},
                    {"mach", "macl"},
                )
            elif d == 14:
                S("{ u64 v = (u64)%s + %s + t; %s = (u32)v; t = v >> 32 & 1; }" % (a, b, N), {N, M, "t"}, {N, "t"})
            elif d == 15:
                S("{ s64 v = (s64)(s32)%s + (s32)%s; %s = (u32)v; t = v != (s32)v; }" % (a, b, N), {N, M}, {N, "t"})
        elif top == 4:
            k = op & 255
            if d == 15:
                S("MACW(%s, %s);" % (N, M), {N, M, "mach", "macl"}, {N, M, "mach", "macl"}, R=True)
            elif k in (0x00, 0x20):
                S("t = %s >> 31; %s <<= 1;" % (N, N), {N}, {N, "t"})
            elif k == 0x01:
                S("t = %s & 1; %s >>= 1;" % (N, N), {N}, {N, "t"})
            elif k == 0x21:
                S("t = %s & 1; %s = (u32)((s32)%s >> 1);" % (N, N, N), {N}, {N, "t"})
            elif k == 0x04:
                S("t = %s >> 31; %s = %s << 1 | t;" % (N, N, N), {N}, {N, "t"})
            elif k == 0x05:
                S("t = %s & 1; %s = %s >> 1 | t << 31;" % (N, N, N), {N}, {N, "t"})
            elif k == 0x24:
                S("{ u32 v = %s >> 31; %s = %s << 1 | t; t = v; }" % (N, N, N), {N, "t"}, {N, "t"})
            elif k == 0x25:
                S("{ u32 v = %s & 1; %s = %s >> 1 | t << 31; t = v; }" % (N, N, N), {N, "t"}, {N, "t"})
            elif k in (0x08, 0x18, 0x28):
                S("%s <<= %d;" % (N, {0x08: 2, 0x18: 8, 0x28: 16}[k]), {N}, {N})
            elif k in (0x09, 0x19, 0x29):
                S("%s >>= %d;" % (N, {0x09: 2, 0x19: 8, 0x29: 16}[k]), {N}, {N})
            elif k == 0x10:
                S("t = --%s == 0;" % N, {N}, {N, "t"})
            elif k == 0x11:
                S("t = (s32)%s >= 0;" % N, {N}, {"t"})
            elif k == 0x15:
                S("t = (s32)%s > 0;" % N, {N}, {"t"})
            elif k in (0x02, 0x12, 0x22, 0x13, 0x03, 0x23):
                src = {0x02: "mach", 0x12: "macl", 0x22: "pr", 0x13: "gbr", 0x03: "GET_SR()", 0x23: "s->vbr"}[k]
                S("%s -= 4; W32(%s, %s);" % (N, N, src), {N, src if k not in (3, 0x23) else "t"}, {N}, W=True)
            elif k in (0x06, 0x16, 0x26, 0x17):
                dst = {0x06: "mach", 0x16: "macl", 0x26: "pr", 0x17: "gbr"}[k]
                S("%s = R32(%s); %s += 4;" % (dst, N, N), {N}, {N, dst}, R=True)
            elif k == 0x07:
                S("SET_SR(R32(%s)); %s += 4;" % (N, N), {N}, {N, "t"}, R=True)
            elif k == 0x27:
                S("s->vbr = R32(%s); %s += 4;" % (N, N), {N}, {N}, R=True)
            elif k in (0x0A, 0x1A, 0x2A, 0x1E):
                dst = {0x0A: "mach", 0x1A: "macl", 0x2A: "pr", 0x1E: "gbr"}[k]
                S("%s = %s;" % (dst, N), {N}, {dst})
            elif k == 0x0E:
                S("SET_SR(%s);" % N, {N}, {"t"})
            elif k == 0x2E:
                S("s->vbr = %s;" % N, {N})
            elif k == 0x0B:
                B("jsr", reg=N, rd={N}, wr={"pr"})
            elif k == 0x2B:
                B("jmp", reg=N, rd={N})
            elif k == 0x1B:
                S("{ u32 v = R8(%s); t = v == 0; W8(%s, v | 0x80); }" % (N, N), {N}, {"t"}, R=True, W=True)
        elif top == 5:
            S("%s = R32(%s + %d);" % (N, M, d * 4), {M}, {N}, R=True)
        elif top == 6:
            if d < 3:
                S("%s = %s(%s);" % (N, ("(u32)(s32)(s8)R8", "(u32)(s32)(s16)R16", "R32")[d], M), {M}, {N}, R=True)
            elif d == 3:
                S("%s = %s;" % (N, M), {M}, {N})
            elif 4 <= d <= 6:
                f = ("(u32)(s32)(s8)R8", "(u32)(s32)(s16)R16", "R32")[d - 4]
                S(
                    "{ u32 a = %s; %s%s = %s(a); }" % (M, "%s += %d; " % (M, 1 << d - 4) if n != m else "", N, f),
                    {M},
                    {N, M},
                    R=True,
                )
            elif d == 7:
                S("%s = ~%s;" % (N, M), {M}, {N})
            elif d == 8:
                S("%s = (%s & 0xffff0000u) | (%s & 255) << 8 | (%s >> 8 & 255);" % (N, M, M, M), {M}, {N})
            elif d == 9:
                S("%s = %s << 16 | %s >> 16;" % (N, M, M), {M}, {N})
            elif d == 10:
                S("{ u64 v = (u64)0 - %s - t; %s = (u32)v; t = v >> 32 & 1; }" % (M, N), {M, "t"}, {N, "t"})
            elif d == 11:
                S("%s = 0u - %s;" % (N, M), {M}, {N})
            else:
                S(
                    "%s = %s;" % (N, ("(u32)(u8)", "(u32)(u16)", "(u32)(s32)(s8)", "(u32)(s32)(s16)")[d - 12] + M),
                    {M},
                    {N},
                )
        elif top == 7:
            S("%s += %s;" % (N, "%d" % sx(op & 255, 8)), {N}, {N})
        elif top == 8:
            k = n
            if k == 0:
                S("W8(%s + %d, r0);" % (M, d), {M, "r0"}, W=True)
            elif k == 1:
                S("W16(%s + %d, r0);" % (M, d * 2), {M, "r0"}, W=True)
            elif k == 4:
                S("r0 = (u32)(s32)(s8)R8(%s + %d);" % (M, d), {M}, {"r0"}, R=True)
            elif k == 5:
                S("r0 = (u32)(s32)(s16)R16(%s + %d);" % (M, d * 2), {M}, {"r0"}, R=True)
            elif k == 8:
                S("t = r0 == %du;" % (sx(op & 255, 8) & 0xFFFFFFFF), {"r0"}, {"t"})
            elif k in (9, 11, 13, 15):
                B(
                    "bt" if k in (9, 13) else "bf",
                    pc + 4 + 2 * sx(op & 255, 8),
                    delay=k > 12,
                    cond="t" if k in (9, 13) else "!t",
                    rd={"t"},
                )
        elif top == 9:
            a = pc + 4 + 2 * (op & 255)
            i.lit = (a, 2)
            v = sx(s.u16(a), 16) & 0xFFFFFFFF
            i.const = v
            S("%s = 0x%xu;" % (N, v), (), {N})
        elif top == 10:
            B("bra", pc + 4 + 2 * sx(op & 0xFFF, 12))
        elif top == 11:
            B("bsr", pc + 4 + 2 * sx(op & 0xFFF, 12), wr={"pr"})
        elif top == 12:
            v = op & 255
            if n < 3:
                k = 1 << n
                S("W%d(gbr + %d, r0);" % (8 * k, v * k), {"gbr", "r0"}, W=True)
            elif 4 <= n <= 6:
                k = 1 << n - 4
                S(
                    "r0 = %s(gbr + %d);" % (("(u32)(s32)(s8)R8", "(u32)(s32)(s16)R16", "R32")[n - 4], v * k),
                    {"gbr"},
                    {"r0"},
                    R=True,
                )
            elif n == 7:
                a = (pc + 4 & ~3) + 4 * v
                i.mova = a
                S("r0 = 0x%xu;" % (s.addr(a)), (), {"r0"})
                i.const = s.addr(a)
            elif n == 8:
                S("t = (r0 & %d) == 0;" % v, {"r0"}, {"t"})
            elif n == 9:
                S("r0 &= %d;" % v, {"r0"}, {"r0"})
            elif n == 10:
                S("r0 ^= %d;" % v, {"r0"}, {"r0"})
            elif n == 11:
                S("r0 |= %d;" % v, {"r0"}, {"r0"})
            elif n in (13, 14, 15):
                S(
                    "{ u32 a = gbr + r0; W8(a, R8(a) %s %d); }" % ({13: "&", 14: "^", 15: "|"}[n], v),
                    {"gbr", "r0"},
                    R=True,
                    W=True,
                )
        elif top == 13:
            a = (pc + 4 & ~3) + 4 * (op & 255)
            i.lit = (a, 4)
            i.const = s.u32(a)
            S("%s = 0x%xu;" % (N, i.const), (), {N})
        elif top == 14:
            v = sx(op & 255, 8) & 0xFFFFFFFF
            i.const = v
            S("%s = 0x%xu;" % (N, v), (), {N})
        if i.kind == "seq" and not i.c and op != 9:
            raise Unknown("sh2 opcode %04x at %05x" % (op, pc))
        return i

    def addr(s, a):
        return 0x06000000 + a
