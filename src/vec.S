// The two inner loops of the native geometry on the PSP's vector unit. tools/vec2c.py makes the same in C out of this file for the
// PC and MIPS builds, so keep to the instructions it knows. (vdot instead of vtfm4: same time, no doubt about rows and columns.)
.set noreorder
.set noat
.text
.globl vec_corners
.globl vec_shapes
.ent vec_corners
// vec_corners(const s16 *in /* x y z 1, by fours */, Corner *out, int fours, const float *k)
// k: rows for x*z, y*z, z, near - z; four sides of the view; 0 0 0 0; 1 2 4 8; 16 . . .
vec_corners:
 lv.q C700,0($7)
 lv.q C710,16($7)
 lv.q C720,32($7)
 lv.q C730,48($7)
 lv.q C600,64($7)
 lv.q C610,80($7)
 lv.q C620,96($7)
 lv.q C630,112($7)
 lv.q C500,128($7)
 lv.q C510,144($7)
 lv.q C520,160($7)
1:
 lv.q C400,0($4)
 lv.q C410,16($4)
 vs2i.p C000,C400
 vs2i.p C010,C402
 vs2i.p C020,C410
 vs2i.p C030,C412
 vi2f.q C000,C000,16
 vi2f.q C010,C010,16
 vi2f.q C020,C020,16
 vi2f.q C030,C030,16
 addiu $6,$6,-1
 vdot.q S102,C720,C000
 vdot.q S112,C720,C010
 vdot.q S122,C720,C020
 vdot.q S132,C720,C030
 vdot.q S100,C700,C000
 vdot.q S110,C700,C010
 vdot.q S120,C700,C020
 vdot.q S130,C700,C030
 vdot.q S101,C710,C000
 vdot.q S111,C710,C010
 vdot.q S121,C710,C020
 vdot.q S131,C710,C030
 vrcp.q C300,R102
 vdot.q S103,C730,C000
 vdot.q S113,C730,C010
 vdot.q S123,C730,C020
 vdot.q S133,C730,C030
 vdot.q S200,C600,C000
 vdot.q S201,C610,C000
 vdot.q S202,C620,C000
 vdot.q S203,C630,C000
 vdot.q S210,C600,C010
 vdot.q S211,C610,C010
 vmul.q R100,R100,C300
 vmul.q R101,R101,C300
 vdot.q S212,C620,C010
 vdot.q S213,C630,C010
 vdot.q S220,C600,C020
 vdot.q S221,C610,C020
 vdot.q S222,C620,C020
 vdot.q S223,C630,C020
 vdot.q S230,C600,C030
 vdot.q S231,C610,C030
 vdot.q S232,C620,C030
 vdot.q S233,C630,C030
 vslt.q C200,C200,C500
 vsge.q C310,R103,C500
 sv.q C100,0($5)
 sv.q C110,16($5)
 vslt.q C210,C210,C500
 vdot.q S320,C200,C510
 vscl.q C310,C310,S520
 vslt.q C220,C220,C500
 vdot.q S321,C210,C510
 sv.q C120,32($5)
 sv.q C130,48($5)
 vslt.q C230,C230,C500
 vdot.q S322,C220,C510
 addiu $4,$4,32
 vdot.q S323,C230,C510
 vadd.q C320,C320,C310
 vf2iz.q C320,C320,0
 sv.s S320,12($5)
 sv.s S321,28($5)
 sv.s S322,44($5)
 sv.s S323,60($5)
 bne $6,$0,1b
 addiu $5,$5,64
 jr $31
 nop
.end vec_corners

.ent vec_shapes
// vec_shapes(void *const *list /* four corners and the shape's words, 5 pointers each */, float *out /* 12 each */, int n, const float *k)
// out: least x y z, shade; greatest x y z, -; turn of the first three, turn of all, z of three, z of four
vec_shapes:
 lv.q C700,0($7)
1:
 lw $8,0($4)
 lw $9,4($4)
 lw $10,8($4)
 lw $11,12($4)
 lw $12,16($4)
 lv.q C000,0($8)
 lv.q C010,0($9)
 lv.q C020,0($10)
 lv.q C030,0($11)
 lv.s S300,8($12)
 lv.s S301,12($12)
 vmin.q C100,C000,C010
 vmin.q C110,C020,C030
 vmax.q C120,C000,C010
 vmax.q C130,C020,C030
 vsub.p C200,C010,C000
 vsub.p C210,C020,C010
 vsub.p C202,C020,C000
 vsub.p C212,C030,C010
 vs2i.p C310,C300
 vadd.s S230,S002,S012
 vmin.q C100,C100,C110
 vmax.q C120,C120,C130
 vi2f.q C310,C310,16
 vdet.p S220,C200,C210
 vdet.p S221,C202,C212
 vadd.s S222,S230,S022
 addiu $4,$4,20
 addiu $6,$6,-1
 vdot.q S320,C310,C700
 sv.q C120,16($5)
 vadd.s S223,S222,S032
 vf2id.s S103,S320,0
 sv.q C220,32($5)
 sv.q C100,0($5)
 bne $6,$0,1b
 addiu $5,$5,48
 jr $31
 nop
.end vec_shapes
