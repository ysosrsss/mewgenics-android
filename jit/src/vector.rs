//! SSE instructions as one or two vector operations. `lower.rs` and `lower_ext.rs` take most of them apart into 4 to 64
//! scalar ones, each with a trip from the vector registers to the general ones and back; they remain for the tests without
//! identity-mapped memory.

use crate::lower::{mf_xmm, xmm_index, Lowerer};
use cranelift_codegen::ir::condcodes::{FloatCC, IntCC};
use cranelift_codegen::ir::types::{self, Type};
use cranelift_codegen::ir::{ConstantData, InstBuilder, MachMemFlags, Value};
use iced_x86::{Instruction, Mnemonic, OpKind};

const F32X4: Type = types::F32X4;
const F64X2: Type = types::F64X2;
const I8X16: Type = types::I8X16;
const I16X8: Type = types::I16X8;
const I32X4: Type = types::I32X4;
const I64X2: Type = types::I64X2;

/// Bytes of a shuffle of `n`-byte lanes: lane numbers of the first operand, then of the second.
fn bytes_of(lanes: &[u8]) -> [u8; 16] {
    let n = 16 / lanes.len();
    core::array::from_fn(|i| lanes[i / n] * n as u8 + (i % n) as u8)
}

impl<'a, 'b> Lowerer<'a, 'b> {
    fn le_cast(&mut self, ty: Type, v: Value) -> Value {
        if self.b.func.dfg.value_type(v) == ty {
            return v;
        }
        let le = MachMemFlags::new().with_endianness(cranelift_codegen::ir::Endianness::Little);
        self.b.ins().bitcast(ty, le, v)
    }

    fn vload(&mut self, ins: &Instruction, op: u32, ty: Type) -> Value {
        self.load_xmm_v128(ins, op, ty)
    }

    /// The low 8 bytes of an operand; the rest is undefined for a register and zero for memory.
    fn vload_low(&mut self, ins: &Instruction, op: u32, ty: Type) -> Value {
        if ins.op_kind(op) == OpKind::Register {
            return self.vload(ins, op, ty);
        }
        let a = self.effective_addr(ins);
        let v = self.mem_load_f(a, true);
        let v = self.b.ins().scalar_to_vector(F64X2, v);
        self.le_cast(ty, v)
    }

    fn vstore(&mut self, ins: &Instruction, v: Value) {
        self.cstore(mf_xmm(), v, Self::xmm_offset(xmm_index(ins.op0_register()).unwrap()));
    }

    fn vconst(&mut self, ty: Type, bytes: &[u8; 16]) -> Value {
        let c = self.b.func.dfg.constants.insert(ConstantData::from(&bytes[..]));
        self.b.ins().vconst(ty, c)
    }

    fn vzero(&mut self, ty: Type) -> Value {
        self.vconst(ty, &[0; 16])
    }

    fn vshuffle(&mut self, a: Value, b: Value, mask: [u8; 16]) -> Value {
        let (a, b) = (self.le_cast(I8X16, a), self.le_cast(I8X16, b));
        let m = self.b.func.dfg.immediates.push(ConstantData::from(&mask[..]));
        self.b.ins().shuffle(a, b, m)
    }

    /// Lanes of `a` (0..n) and `b` (n..2n).
    fn vlanes(&mut self, a: Value, b: Value, lanes: &[u8]) -> Value {
        self.vshuffle(a, b, bytes_of(lanes))
    }

    /// Four 32-bit lanes of one register. What ARM has no instruction for becomes a table lookup in it.
    fn vlanes1(&mut self, a: Value, l: [u8; 4]) -> Value {
        let direct = l[0] == l[1] && l[1] == l[2] && l[2] == l[3]
            || (1..4).all(|i| l[i] == (l[i - 1] + 1) % 4)
            || matches!(l, [0, 0, 1, 1] | [2, 2, 3, 3] | [0, 2, 0, 2] | [1, 3, 1, 3] | [0, 1, 0, 1] | [2, 3, 2, 3]
                | [0, 0, 2, 2] | [1, 1, 3, 3] | [1, 0, 3, 2]);
        if direct {
            let second: [u8; 4] = match l {
                [0, 0, 1, 1] | [2, 2, 3, 3] | [0, 0, 2, 2] | [1, 1, 3, 3] => [l[0], l[1] + 4, l[2], l[3] + 4],
                [0, 2, 0, 2] | [1, 3, 1, 3] | [0, 1, 0, 1] | [2, 3, 2, 3] => [l[0], l[1], l[2] + 4, l[3] + 4],
                _ if l[0] == l[1] || l == [1, 0, 3, 2] => l,
                _ => core::array::from_fn(|i| l[0] + i as u8),
            };
            return self.vlanes(a, a, &second);
        }
        let a = self.le_cast(I8X16, a);
        let m = self.vconst(I8X16, &bytes_of(&l));
        self.b.ins().swizzle(a, m)
    }

    /// Float lanes to integers as x86 does it; see `cvt_to_int`.
    fn vcvt_to_int(&mut self, v: Value) -> Value {
        let lim = self.b.ins().f32const(2_147_483_648.0);
        let lim = self.b.ins().splat(F32X4, lim);
        let mag = self.b.ins().fabs(v);
        let ok = self.b.ins().fcmp(FloatCC::LessThan, mag, lim);
        let i = self.b.ins().fcvt_to_sint_sat(I32X4, v);
        let min = self.b.ins().iconst(types::I32, i32::MIN as u32 as i64);
        let min = self.b.ins().splat(I32X4, min);
        self.b.ins().bitselect(ok, i, min)
    }

    fn vselect(&mut self, mask: Value, ty: Type, a: Value, b: Value) -> Value {
        let mask = self.le_cast(ty, mask);
        self.b.ins().bitselect(mask, a, b)
    }

    /// Shift of all lanes by a count of at most bits - 1.
    fn vshift(&mut self, m: Mnemonic, v: Value, cnt: Value) -> Value {
        match m {
            Mnemonic::Psllw | Mnemonic::Pslld | Mnemonic::Psllq => self.b.ins().ishl(v, cnt),
            Mnemonic::Psrlw | Mnemonic::Psrld | Mnemonic::Psrlq => self.b.ins().ushr(v, cnt),
            _ => self.b.ins().sshr(v, cnt),
        }
    }

    /// `true` if the instruction was one of these.
    pub(crate) fn lower_vector(&mut self, ins: &Instruction) -> bool {
        use Mnemonic::*;
        if !self.identity_mem {
            return false;
        }
        let m = ins.mnemonic();
        let same = ins.op1_kind() == OpKind::Register && ins.op0_register() == ins.op1_register();
        let out = match m {
            Minps | Maxps | Minpd | Maxpd => {
                let ty = if matches!(m, Minps | Maxps) { F32X4 } else { F64X2 };
                let a = self.vload(ins, 0, ty);
                let b = self.vload(ins, 1, ty);
                // the second one if they are equal or one is a NaN
                let cc = if matches!(m, Minps | Minpd) { FloatCC::LessThan } else { FloatCC::GreaterThan };
                let c = self.b.ins().fcmp(cc, a, b);
                self.vselect(c, ty, a, b)
            }
            Cmpps | Cmppd => {
                let ty = if m == Cmpps { F32X4 } else { F64X2 };
                let a = self.vload(ins, 0, ty);
                let b = self.vload(ins, 1, ty);
                let (cc, not) = match ins.immediate8() & 7 {
                    0 => (FloatCC::Equal, false),
                    1 => (FloatCC::LessThan, false),
                    2 => (FloatCC::LessThanOrEqual, false),
                    3 => (FloatCC::Ordered, true),
                    4 => (FloatCC::Equal, true),
                    5 => (FloatCC::LessThan, true),
                    6 => (FloatCC::LessThanOrEqual, true),
                    _ => (FloatCC::Ordered, false),
                };
                let c = if cc == FloatCC::Ordered {
                    let x = self.b.ins().fcmp(FloatCC::Equal, a, a);
                    let y = self.b.ins().fcmp(FloatCC::Equal, b, b);
                    self.b.ins().band(x, y)
                } else {
                    self.b.ins().fcmp(cc, a, b)
                };
                if not { self.b.ins().bnot(c) } else { c }
            }
            Shufps => {
                let i = ins.immediate8();
                let l = [i & 3, i >> 2 & 3, i >> 4 & 3, i >> 6];
                let a = self.vload(ins, 0, F32X4);
                if same {
                    self.vlanes1(a, l)
                } else {
                    let b = self.vload(ins, 1, F32X4);
                    self.vlanes(a, b, &[l[0], l[1], l[2] + 4, l[3] + 4])
                }
            }
            Pshufd => {
                let i = ins.immediate8();
                let a = self.vload(ins, 1, I32X4);
                self.vlanes1(a, [i & 3, i >> 2 & 3, i >> 4 & 3, i >> 6])
            }
            Pshuflw | Pshufhw => {
                let i = ins.immediate8();
                let mut l: [u8; 8] = core::array::from_fn(|k| k as u8);
                let base = if m == Pshufhw { 4 } else { 0 };
                for k in 0..4 {
                    l[base + k] = base as u8 + (i >> (2 * k) & 3);
                }
                let a = self.vload(ins, 1, I8X16);
                let c = self.vconst(I8X16, &bytes_of(&l));
                self.b.ins().swizzle(a, c)
            }
            Shufpd => {
                let i = ins.immediate8();
                let a = self.vload(ins, 0, F64X2);
                let b = self.vload(ins, 1, F64X2);
                self.vlanes(a, b, &[i & 1, (i >> 1 & 1) + 2])
            }
            Unpcklps | Unpckhps | Punpckldq | Punpckhdq => {
                let a = self.vload(ins, 0, I32X4);
                let b = self.vload(ins, 1, I32X4);
                self.vlanes(a, b, if matches!(m, Unpcklps | Punpckldq) { &[0, 4, 1, 5] } else { &[2, 6, 3, 7] })
            }
            Movlhps | Punpcklqdq | Unpcklpd => {
                let a = self.vload(ins, 0, I64X2);
                let b = self.vload_low(ins, 1, I64X2);
                self.vlanes(a, b, &[0, 2])
            }
            Punpckhqdq | Unpckhpd => {
                let a = self.vload(ins, 0, I64X2);
                let b = self.vload(ins, 1, I64X2);
                self.vlanes(a, b, &[1, 3])
            }
            Movhlps => {
                let a = self.vload(ins, 0, F64X2);
                let b = self.vload(ins, 1, F64X2);
                let h = self.b.ins().extractlane(b, 1);
                self.b.ins().insertlane(a, h, 0)
            }
            Punpcklbw | Punpckhbw => {
                let a = self.vload(ins, 0, I8X16);
                let b = self.vload(ins, 1, I8X16);
                let base = if m == Punpckhbw { 8 } else { 0 };
                self.vshuffle(a, b, core::array::from_fn(|i| base + i as u8 / 2 + (i as u8 % 2) * 16))
            }
            Punpcklwd | Punpckhwd => {
                let a = self.vload(ins, 0, I16X8);
                let b = self.vload(ins, 1, I16X8);
                let base = if m == Punpckhwd { 4 } else { 0 };
                let l: [u8; 8] = core::array::from_fn(|i| base + i as u8 / 2 + (i as u8 % 2) * 8);
                self.vlanes(a, b, &l)
            }
            Movhps | Movhpd | Movlps | Movlpd => {
                let lane = matches!(m, Movhps | Movhpd) as u8;
                if ins.op0_kind() == OpKind::Memory {
                    let v = self.vload(ins, 1, F64X2);
                    let v = self.b.ins().extractlane(v, lane);
                    let a = self.effective_addr(ins);
                    self.b.ins().store(MachMemFlags::new(), v, a, 0);
                    return true;
                }
                let a = self.effective_addr(ins);
                let v = self.mem_load_f(a, true);
                let d = self.vload(ins, 0, F64X2);
                self.b.ins().insertlane(d, v, lane)
            }
            Psrldq | Pslldq => {
                let n = ins.immediate8().min(16);
                let a = self.vload(ins, 0, I8X16);
                let z = self.vzero(I8X16);
                if m == Psrldq {
                    self.vshuffle(a, z, core::array::from_fn(|i| i as u8 + n))
                } else {
                    self.vshuffle(z, a, core::array::from_fn(|i| i as u8 + 16 - n))
                }
            }
            Cvtdq2ps => {
                let v = self.vload(ins, 1, I32X4);
                self.b.ins().fcvt_from_sint(F32X4, v)
            }
            Cvttps2dq | Cvtps2dq => {
                let v = self.vload(ins, 1, F32X4);
                let v = if m == Cvtps2dq { self.b.ins().nearest(v) } else { v };
                self.vcvt_to_int(v)
            }
            // Compilers use these three for a single number too: then it stays one, in lane 0.
            Cvtdq2pd | Cvtps2pd | Cvtpd2ps => {
                let from = match m { Cvtdq2pd => types::I32, Cvtps2pd => types::F32, _ => types::F64 };
                let d = xmm_index(ins.op0_register()).unwrap();
                let known = (ins.op1_kind() == OpKind::Register).then(|| self.known_lane0(xmm_index(ins.op1_register()).unwrap(), from)).flatten();
                let one = known.map(|(v, zext)| {
                    let v = match m {
                        Cvtdq2pd => self.b.ins().fcvt_from_sint(types::F64, v),
                        Cvtps2pd => self.b.ins().fpromote(types::F64, v),
                        _ => self.b.ins().fdemote(types::F32, v),
                    };
                    (v, zext)
                });
                if let Some((v, true)) = one {
                    self.xmm_set_zext(d, v);
                    return true;
                }
                let r = match m {
                    Cvtdq2pd => {
                        let v = self.vload_low(ins, 1, I32X4);
                        let v = self.b.ins().swiden_low(v);
                        self.b.ins().fcvt_from_sint(F64X2, v)
                    }
                    Cvtps2pd => {
                        let v = self.vload_low(ins, 1, F32X4);
                        self.b.ins().fvpromote_low(v)
                    }
                    _ => {
                        let v = self.vload(ins, 1, F64X2);
                        self.b.ins().fvdemote(v)
                    }
                };
                self.vstore(ins, r);
                if let Some((v, _)) = one {
                    self.set_known_lane0(d, v);
                }
                return true;
            }
            Movmskps | Movmskpd | Pmovmskb => {
                let v = self.vload(ins, 1, match m { Movmskps => I32X4, Movmskpd => I64X2, _ => I8X16 });
                let r = self.b.ins().vhigh_bits(types::I32, v);
                let r = self.b.ins().uextend(types::I64, r);
                self.write_op(ins, 0, r, self.op_size(ins, 0));
                return true;
            }
            Psllw | Pslld | Psllq | Psrlw | Psrld | Psrlq | Psraw | Psrad => {
                let (ty, bits) = match m {
                    Psllw | Psrlw | Psraw => (I16X8, 16),
                    Pslld | Psrld | Psrad => (I32X4, 32),
                    _ => (I64X2, 64),
                };
                let arith = matches!(m, Psraw | Psrad);
                if ins.op1_kind() == OpKind::Immediate8 {
                    let n = ins.immediate8() as i64;
                    let a = self.vload(ins, 0, ty);
                    if n >= bits && !arith {
                        self.vzero(ty)
                    } else {
                        let n = self.b.ins().iconst(types::I32, n.min(bits - 1));
                        self.vshift(m, a, n)
                    }
                } else {
                    let c = self.vload_low(ins, 1, I64X2);
                    let c = self.b.ins().extractlane(c, 0);
                    let a = self.vload(ins, 0, ty);
                    let over = self.b.ins().icmp_imm_u(IntCC::UnsignedGreaterThanOrEqual, c, bits);
                    let max = self.b.ins().iconst(types::I64, bits - 1);
                    let c = self.b.ins().select(over, max, c);
                    let c = self.b.ins().ireduce(types::I32, c);
                    let r = self.vshift(m, a, c);
                    if arith {
                        r
                    } else {
                        let z = self.vzero(ty);
                        self.b.ins().select(over, z, r)
                    }
                }
            }
            Packsswb | Packuswb | Packssdw | Packusdw => {
                let ty = if matches!(m, Packsswb | Packuswb) { I16X8 } else { I32X4 };
                let a = self.vload(ins, 0, ty);
                let b = self.vload(ins, 1, ty);
                if matches!(m, Packsswb | Packssdw) { self.b.ins().snarrow(a, b) } else { self.b.ins().unarrow(a, b) }
            }
            Pmulld | Pmullw => {
                let ty = if m == Pmulld { I32X4 } else { I16X8 };
                let a = self.vload(ins, 0, ty);
                let b = self.vload(ins, 1, ty);
                self.b.ins().imul(a, b)
            }
            Pmulhw | Pmulhuw => {
                let a = self.vload(ins, 0, I16X8);
                let b = self.vload(ins, 1, I16X8);
                let (lo, hi) = self.vmul_wide(a, b, m == Pmulhw);
                self.vlanes(lo, hi, &[1, 3, 5, 7, 9, 11, 13, 15])
            }
            Pmaddwd => {
                let a = self.vload(ins, 0, I16X8);
                let b = self.vload(ins, 1, I16X8);
                let (lo, hi) = self.vmul_wide(a, b, true);
                self.b.ins().iadd_pairwise(lo, hi)
            }
            Pmuludq | Pmuldq => {
                let a = self.vload(ins, 0, I32X4);
                let b = self.vload(ins, 1, I32X4);
                // lanes 0 and 2 next to each other
                let a = self.vlanes(a, a, &[0, 2, 4, 6]);
                let b = self.vlanes(b, b, &[0, 2, 4, 6]);
                let (a, b) = (self.le_cast(I32X4, a), self.le_cast(I32X4, b));
                let (a, b) = if m == Pmuldq {
                    (self.b.ins().swiden_low(a), self.b.ins().swiden_low(b))
                } else {
                    (self.b.ins().uwiden_low(a), self.b.ins().uwiden_low(b))
                };
                self.b.ins().imul(a, b)
            }
            Pminub | Pmaxub | Pminsb | Pmaxsb | Pminuw | Pmaxuw | Pminsw | Pmaxsw | Pminud | Pmaxud | Pminsd | Pmaxsd => {
                let ty = match m {
                    Pminub | Pmaxub | Pminsb | Pmaxsb => I8X16,
                    Pminuw | Pmaxuw | Pminsw | Pmaxsw => I16X8,
                    _ => I32X4,
                };
                let a = self.vload(ins, 0, ty);
                let b = self.vload(ins, 1, ty);
                match m {
                    Pminub | Pminuw | Pminud => self.b.ins().umin(a, b),
                    Pmaxub | Pmaxuw | Pmaxud => self.b.ins().umax(a, b),
                    Pminsb | Pminsw | Pminsd => self.b.ins().smin(a, b),
                    _ => self.b.ins().smax(a, b),
                }
            }
            Paddsb | Paddsw | Paddusb | Paddusw | Psubsb | Psubsw | Psubusb | Psubusw => {
                let ty = if matches!(m, Paddsb | Paddusb | Psubsb | Psubusb) { I8X16 } else { I16X8 };
                let a = self.vload(ins, 0, ty);
                let b = self.vload(ins, 1, ty);
                match m {
                    Paddsb | Paddsw => self.b.ins().sadd_sat(a, b),
                    Paddusb | Paddusw => self.b.ins().uadd_sat(a, b),
                    Psubsb | Psubsw => self.b.ins().ssub_sat(a, b),
                    _ => self.b.ins().usub_sat(a, b),
                }
            }
            Pavgb | Pavgw => {
                let ty = if m == Pavgb { I8X16 } else { I16X8 };
                let a = self.vload(ins, 0, ty);
                let b = self.vload(ins, 1, ty);
                self.b.ins().avg_round(a, b)
            }
            Pmovzxbw | Pmovzxwd | Pmovzxdq | Pmovsxbw | Pmovsxwd | Pmovsxdq => {
                let ty = match m { Pmovzxbw | Pmovsxbw => I8X16, Pmovzxwd | Pmovsxwd => I16X8, _ => I32X4 };
                let a = self.vload_low(ins, 1, ty);
                if matches!(m, Pmovzxbw | Pmovzxwd | Pmovzxdq) { self.b.ins().uwiden_low(a) } else { self.b.ins().swiden_low(a) }
            }
            Roundps | Roundpd => {
                let a = self.vload(ins, 1, if m == Roundps { F32X4 } else { F64X2 });
                self.emit_x86_fround(a, ins.immediate8())
            }
            _ => return false,
        };
        self.vstore(ins, out);
        true
    }

    /// Products of all 16-bit lanes, as two vectors of 32-bit ones.
    fn vmul_wide(&mut self, a: Value, b: Value, signed: bool) -> (Value, Value) {
        let w = |s: &mut Self, v: Value| {
            if signed { (s.b.ins().swiden_low(v), s.b.ins().swiden_high(v)) } else { (s.b.ins().uwiden_low(v), s.b.ins().uwiden_high(v)) }
        };
        let (al, ah) = w(self, a);
        let (bl, bh) = w(self, b);
        (self.b.ins().imul(al, bl), self.b.ins().imul(ah, bh))
    }
}
