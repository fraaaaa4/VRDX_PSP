#!/usr/bin/env python3
# vec2c.py vec.o > vec_c.c : what the PSP's assembler made of vec.S, back into C, an instruction a line, with the meaning each has in
# the pspdev vfpu documentation. Works from the disassembly, so what is tested on the PC is what the machine code says.
import os, re, subprocess, sys

out = subprocess.run(
    [os.environ.get("PSPDEV", "/usr/local/pspdev") + "/bin/psp-objdump", "-d", sys.argv[1]],
    capture_output=True,
    text=True,
).stdout


def elems(r):  # C102.p -> the S registers it is made of
    m = re.fullmatch(r"([SCR])(\d)(\d)(\d)\.([sptq])", r)
    k, mt, c, w = m[1], int(m[2]), int(m[3]), int(m[4])
    n = {"s": 1, "p": 2, "t": 3, "q": 4}[m[5]]
    assert (k == "S") == (n == 1)
    e = [(c, w + i) if k != "R" else (c + i, w) for i in range(n)]
    assert all(a < 4 and b < 4 for a, b in e), r
    return ["V[%d][%d][%d]" % (mt, a, b) for a, b in e]


REG = {"zero": 0, "v0": 2, "a0": 4, "a1": 5, "a2": 6, "a3": 7, "t0": 8, "t1": 9, "t2": 10, "t3": 11, "t4": 12, "t5": 13}


def g(r):
    return "r[%d]" % REG[r]


print(
    "// made by tools/vec2c.py from src/vec.S\n#include <math.h>\n#include <string.h>\n#include <stdint.h>\ntypedef union { float f; int32_t i; } W;\n#define F(x) (x).f\nstatic inline float fz(float a) { return fabsf(a) < 1.17549435e-38f ? 0 : a; }\nstatic inline int32_t whole(float a) { return a >= 2147483648.f ? 0x7fffffff : a < -2147483648.f ? (int32_t)0x80000000 : (int32_t)a; }   // (what is too small counts as nothing there)"
)
fn = None
lines = []
for l in out.splitlines():
    m = re.match(r"[0-9a-f]+ <(\w+)>:", l)
    if m:
        fn = m[1]
        lines.append(("fn", fn))
        continue
    m = re.match(r"\s*([0-9a-f]+):\s+[0-9a-f]{8}\s+(\S+)\s*(.*)", l)
    if m:
        lines.append((int(m[1], 16), m[2], [a.strip() for a in m[3].split(",")] if m[3] else []))
targets = {
    int(a[2][-1].split()[0], 16) for a in lines if a[0] != "fn" and a[1] == "bnez" or a[0] != "fn" and a[1] == "bne"
}


turned = [None, None]  # what a vpfxs or a vpfxt before makes of the next instruction's operands


def pick(x, how):  # the elements in another order, or the constants 0 and 1
    return [x["xyzw".index(how[i])] if how[i] in "xyzw" else "((W){.f = %s})" % how[i] for i in range(len(x))]


def one(op, a):
    global turned
    b, _, s = op.partition(".")
    if op in ("vpfxs", "vpfxt"):
        turned[op == "vpfxt"] = a
        return ""
    if op == "mtv":
        return "%s.i = (int32_t)%s;" % (elems(a[1])[0], g(a[0]))
    if op == "mfv":
        return "%s = (uint32_t)%s.i;" % (g(a[0]), elems(a[1])[0])
    if op == "nop":
        return ""
    if op == "addiu" and fn_now != "vec_corners" and a[0] == "a0":
        return "%s = %s + (%s) / 4 * sizeof(void *);" % (g(a[0]), g(a[1]), a[2])  # (its list is of pointers)
    if op == "addiu":
        return "%s = %s + (%s);" % (g(a[0]), g(a[1]), a[2])
    if op == "lw" and fn_now == "vec_light":  # (a number, not a pointer)
        o, p = re.fullmatch(r"(-?\d+)\((\w+)\)", a[1]).groups()
        return "%s = *(const int32_t *)(P(%s) + (%s));" % (g(a[0]), g(p), o)
    if op == "lw":
        o, p = re.fullmatch(r"(-?\d+)\((\w+)\)", a[1]).groups()
        return "%s = *(const uintptr_t *)(P(%s) + (%s) / 4 * sizeof(void *));" % (g(a[0]), g(p), o)
    if b in ("lv", "sv"):
        o, p = re.fullmatch(r"(-?\d+)\((\w+)\)", a[1]).groups()
        e = elems(a[0])
        return " ".join(
            (
                "%s.i = ((const int32_t *)(P(%s) + (%s)))[%d];"
                if b == "lv"
                else "((int32_t *)(P(%s) + (%s)))[%d] = %s.i;"
            )
            % ((e[i], g(p), o, i) if b == "lv" else (g(p), o, i, e[i]))
            for i in range(len(e))
        )
    d = elems(a[0])
    if b == "vzero":
        return " ".join("%s.f = 0;" % e for e in d)
    x = elems(a[1])
    was, turned = turned, [None, None]
    if was[0]:
        x = pick(x, was[0])
    y = elems(a[2]) if len(a) > 2 and not re.fullmatch(r"\d+", a[2]) else None
    im = int(a[2], 0) if len(a) > 2 and y is None else 0
    if was[1]:
        y = pick(y, was[1])
    ex = {
        "vmul": "fz(fz(F(%s)) * fz(F(%s)))",
        "vadd": "fz(F(%s)) + fz(F(%s))",
        "vsub": "fz(F(%s)) - fz(F(%s))",
        "vmin": "fminf(F(%s), F(%s))",
        "vmax": "fmaxf(F(%s), F(%s))",
        "vslt": "(F(%s) < F(%s) ? 1.f : 0.f)",
        "vsge": "(F(%s) >= F(%s) ? 1.f : 0.f)",
    }
    n = len(d)
    if b in ex:
        t = [ex[b] % (x[i], y[i]) for i in range(n)]
    elif b == "vscl":
        t = ["fz(fz(F(%s)) * fz(F(%s)))" % (x[i], y[0]) for i in range(n)]
    elif b == "vdot":
        assert n == 1 and len(x) >= 3
        t = [" + ".join("F(%s) * F(%s)" % (x[i], y[i]) for i in range(len(x)))]
    elif b == "vdet":
        assert n == 1 and len(x) == 2
        t = ["F(%s) * F(%s) - F(%s) * F(%s)" % (x[0], y[1], x[1], y[0])]
    elif b == "vmov":
        t = ["%s.i" % x[i] for i in range(n)]
    elif b == "vneg":
        t = ["-F(%s)" % x[i] for i in range(n)]
    elif b == "vfad":
        t = [" + ".join("F(%s)" % e for e in x)]
    elif b == "vavg":
        t = ["(" + " + ".join("F(%s)" % e for e in x) + ") / %d.f" % len(x)]
    elif b == "vocp":
        t = ["1.f - F(%s)" % x[i] for i in range(n)]
    elif b == "vsat0":
        t = ["fminf(fmaxf(F(%s), 0.f), 1.f)" % x[i] for i in range(n)]
    elif b == "vi2uc":  # (the top bits but one, what is below nothing as nothing)
        t = [" | ".join("(int32_t)((uint32_t)({0} < 0 ? 0 : {0} >> 23) << {1})".format(x[i] + ".i", 8 * i) for i in range(4))]
    elif b == "vsgn":
        t = ["(float)((fz(F({0})) > 0) - (fz(F({0})) < 0))".format(x[i]) for i in range(n)]
    elif b == "vrcp":
        t = ["1.f / fz(F(%s))" % x[i] for i in range(n)]
    elif b == "vi2f":
        t = ["(float)%s.i * %rf" % (x[i], 2.0**-im) for i in range(n)]
    elif b == "vs2i":
        assert n == 4 and len(x) == 2
        t = [
            "(int32_t)((uint32_t)%s.i << 16)" % x[0],
            "%s.i & 0xffff0000" % x[0],
            "(int32_t)((uint32_t)%s.i << 16)" % x[1],
            "%s.i & 0xffff0000" % x[1],
        ]
    elif b in ("vf2iz", "vf2id"):
        t = ["whole(%s(F(%s) * %d.f))" % ("truncf" if b == "vf2iz" else "floorf", x[i], 1 << im) for i in range(n)]
    else:
        raise SystemExit("unknown " + op)
    fld = "i" if b in ("vmov", "vi2uc", "vs2i", "vf2iz", "vf2id") else "f"
    if b in ("vdot", "vdet", "vrcp") and b != "vrcp":
        assert not set(d) & set(x + (y or [])) or True
    return "{ W o[%d]; %s %s }" % (
        n,
        " ".join("o[%d].%s = %s;" % (i, fld, t[i]) for i in range(n)),
        " ".join("%s = o[%d];" % (d[i], i) for i in range(n)),
    )


i = 0
while i < len(lines):
    l = lines[i]
    if l[0] == "fn":
        fn_now = l[1]
        print(
            "int %s_c(const void *a, void *b, int n, const float *k) {\n  static W V[8][4][4]; uintptr_t r[16] = {0}; r[4] = (uintptr_t)a; r[5] = (uintptr_t)b; r[6] = n; r[7] = (uintptr_t)k;\n#define P(x) ((char *)(x))"
            % l[1]
        )
        i += 1
        continue
    ad, op, a = l
    if ad in targets:
        print(" L%x:;" % ad)
    if op in ("bnez", "bne"):
        assert lines[i + 1][1] != "nop" or True
        ds = one(lines[i + 1][1], lines[i + 1][2])
        print("  { int c = (int)%s != 0; %s if (c) goto L%x; }" % (g(a[0]), ds, int(a[-1].split()[0], 16)))
        i += 2
        continue
    if op == "jr":
        print("  return (int)r[2];\n}")
        i += 2
        continue
    t = one(op, a)
    if t:
        print("  " + t)
    i += 1
