//! The half of `difftest.rs` that also runs on ARM64: pieces of code recorded on an x86-64 processor (`MEW_RECORD=file`
//! there) go through the JIT here and must leave the same registers. The files contain game code: never commit them.

use crate::cpu::*;
use crate::decoder::DecodedFunction;
use crate::lower;
use iced_x86::{Decoder, DecoderOptions, Instruction};
use std::collections::{BTreeMap, BTreeSet, HashMap};

pub type State = ([u64; 16], [[u8; 16]; 16]);

pub struct Record<'a> {
    pub lo: u64,
    pub regs: [u64; 16],
    pub xmm: [[u8; 16]; 16],
    pub after: State,
    pub body: &'a [u8],
}

const HEAD: usize = 16 + 2 * (128 + 256);

impl<'a> Record<'a> {
    #[cfg(target_arch = "x86_64")]
    pub fn bytes(&self) -> Vec<u8> {
        let mut v = Vec::with_capacity(HEAD + self.body.len());
        v.extend(self.lo.to_le_bytes());
        v.extend((self.body.len() as u64).to_le_bytes());
        for (r, x) in [(&self.regs, &self.xmm), (&self.after.0, &self.after.1)] {
            v.extend(r.iter().flat_map(|q| q.to_le_bytes()));
            v.extend(x.iter().flatten());
        }
        v.extend(self.body);
        v
    }

    fn read(b: &'a [u8]) -> (Record<'a>, &'a [u8]) {
        let q = |at: usize| u64::from_le_bytes(b[at..at + 8].try_into().unwrap());
        let state = |at: usize| -> State {
            (core::array::from_fn(|i| q(at + i * 8)), core::array::from_fn(|i| b[at + 128 + i * 16..at + 144 + i * 16].try_into().unwrap()))
        };
        let end = HEAD + q(8) as usize;
        let (regs, xmm) = state(16);
        (Record { lo: q(0), regs, xmm, after: state(16 + 384), body: &b[HEAD..end] }, &b[end..])
    }
}

/// The piece with a RET behind it, as a function.
pub fn decoded(lo: u64, body: &[u8], code_lo: u64, code_hi: u64) -> DecodedFunction {
    let mut full = body.to_vec();
    full.push(0xc3);
    let instructions: BTreeMap<u64, Instruction> = Decoder::with_ip(64, &full, lo, DecoderOptions::NONE).iter().map(|i| (i.ip(), i)).collect();
    DecodedFunction {
        entry: lo, bound_lo: lo, bound_hi: lo + full.len() as u64, instructions, block_starts: BTreeSet::from([lo]),
        switches: HashMap::new(), tails: Default::default(), code_lo, code_hi,
    }
}

pub fn run_jit(arena: &crate::arena::WxArena, d: &DecodedFunction, regs: &[u64; 16], xmm: &[[u8; 16]; 16]) -> Result<State, String> {
    // on ARM64 the backend settings of the app
    #[cfg(target_arch = "aarch64")]
    let code = lower::compile_function_for_isa(d, 0, true, lower::aarch64_android_isa(), false)?;
    #[cfg(not(target_arch = "aarch64"))]
    let code = lower::compile_function(d, 0, true)?;
    let mut bytes = code.bytes;
    lower::patch_relocs(&mut bytes, &code.relocs)?;
    let f: SeNtFn64 = unsafe { core::mem::transmute(arena.emit(&bytes)?) };
    let mut c: Box<SeCpu> = unsafe { Box::new(core::mem::zeroed()) };
    let stack = [0x1234u64; 64];
    c.r = *regs;
    c.r[4] = stack[32..].as_ptr() as u64;
    c.xmm = *xmm;
    c.mxcsr = 0x1f80;
    c.flags = 2;
    let rc = f(&mut *c);
    if rc != SE_OK || c.rip != 0x1234 || c.r[4] != stack[33..].as_ptr() as u64 {
        return Err(format!("rc={rc} rip={:x}", c.rip));
    }
    let mut r = c.r;
    r[4] = regs[4];
    Ok((r, c.xmm))
}

pub fn same(a: &State, b: &State) -> Result<(), String> {
    for i in 0..16 {
        if a.0[i] != b.0[i] {
            return Err(format!("r{i}: {:x} / {:x}", a.0[i], b.0[i]));
        }
        // which NaN an operation gives is not defined the same way on every processor
        let same = a.1[i] == b.1[i] || {
            let f = |v: &[u8; 16], k: usize| f32::from_le_bytes(v[k * 4..k * 4 + 4].try_into().unwrap());
            let g = |v: &[u8; 16], k: usize| f64::from_le_bytes(v[k * 8..k * 8 + 8].try_into().unwrap());
            (0..4).all(|k| f(&a.1[i], k).to_bits() == f(&b.1[i], k).to_bits() || (f(&a.1[i], k).is_nan() && f(&b.1[i], k).is_nan()))
                || (0..2).all(|k| g(&a.1[i], k).to_bits() == g(&b.1[i], k).to_bits() || (g(&a.1[i], k).is_nan() && g(&b.1[i], k).is_nan()))
        };
        if !same {
            return Err(format!("xmm{i}: {:02x?} / {:02x?}", a.1[i], b.1[i]));
        }
    }
    Ok(())
}

/// `MEW_REPLAY=file`: the recorded pieces through the JIT of this machine.
#[test]
fn recorded_snippets() {
    let Ok(path) = std::env::var("MEW_REPLAY") else { return };
    let file = std::fs::read(path).unwrap();
    let q = |at: usize| u64::from_le_bytes(file[at..at + 8].try_into().unwrap());
    let arena = crate::arena::WxArena::new();
    let (mut left, mut done, mut bad) = (&file[16..], 0, 0);
    let mut shown = BTreeSet::new();
    while !left.is_empty() {
        let (r, rest) = Record::read(left);
        left = rest;
        done += 1;
        let out = run_jit(&arena, &decoded(r.lo, r.body, q(0), q(8)), &r.regs, &r.xmm).and_then(|b| same(&r.after, &b));
        if let Err(e) = out {
            bad += 1;
            let what = Decoder::with_ip(64, r.body, r.lo, DecoderOptions::NONE).iter().map(|i| format!("{:?}", i.code())).collect::<Vec<_>>().join(" + ");
            if shown.len() < 30 && shown.insert(what.clone()) {
                eprintln!("{what}\n    processor / JIT: {e}");
            }
        }
    }
    eprintln!("{done} recorded snippets, {bad} different");
    assert!(done > 0 && bad == 0);
}
