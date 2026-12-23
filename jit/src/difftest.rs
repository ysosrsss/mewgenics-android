//! Differential test: straight-line pieces of a real x86-64 program run natively and through the JIT, from the same
//! random registers, and must end with the same ones. Needs an x86-64 host and `MEW_EXE=/path/to/Mewgenics.exe`;
//! without it the test does nothing (the repository has no game code).

use crate::cpu::*;
use crate::decoder::{DecodedFunction, MappedPe};
use crate::lower;
use iced_x86::{CpuidFeature, Decoder, DecoderOptions, FlowControl, Instruction, Mnemonic, OpKind, Register};
use std::collections::{BTreeMap, BTreeSet, HashMap};

const CODE: usize = 0x3000_0000;

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0
    }
}

fn usable(ins: &Instruction) -> bool {
    if ins.is_invalid() || ins.flow_control() != FlowControl::Next || ins.has_lock_prefix() || ins.has_rep_prefix() {
        return false;
    }
    if ins.is_privileged() || ins.is_stack_instruction() || ins.fpu_stack_increment_info().writes_top() {
        return false;
    }
    if matches!(ins.mnemonic(), Mnemonic::Div | Mnemonic::Idiv | Mnemonic::Cpuid | Mnemonic::Rdtsc | Mnemonic::Xgetbv
        | Mnemonic::Pcmpestri | Mnemonic::Pcmpistri | Mnemonic::Ldmxcsr | Mnemonic::Stmxcsr | Mnemonic::Pause | Mnemonic::Syscall) {
        return false;
    }
    // Instructions whose result the manuals leave open: BSF/BSR of zero, and the approximate reciprocals.
    if matches!(ins.mnemonic(), Mnemonic::Bsf | Mnemonic::Bsr | Mnemonic::Rcpss | Mnemonic::Rcpps | Mnemonic::Rsqrtss | Mnemonic::Rsqrtps) {
        return false;
    }
    // What the CPUID of the runtime announces (w64_jit.c); the rest is behind checks in the C runtime library.
    if !ins.cpuid_features().iter().all(|f| matches!(f, CpuidFeature::INTEL8086 | CpuidFeature::INTEL186 | CpuidFeature::INTEL286
        | CpuidFeature::INTEL386 | CpuidFeature::INTEL486 | CpuidFeature::X64 | CpuidFeature::CMOV | CpuidFeature::SSE | CpuidFeature::SSE2)) {
        return false;
    }
    (0..ins.op_count()).all(|i| match ins.op_kind(i) {
        OpKind::Register => {
            let r = ins.op_register(i);
            !matches!(r.full_register(), Register::RSP) && (r.is_gpr() || r.is_xmm())
        }
        OpKind::Memory => ins.mnemonic() == Mnemonic::Lea && !ins.is_ip_rel_memory_operand() && ins.memory_base() != Register::RSP,
        OpKind::Immediate8 | OpKind::Immediate16 | OpKind::Immediate32 | OpKind::Immediate64 | OpKind::Immediate8to16
        | OpKind::Immediate8to32 | OpKind::Immediate8to64 | OpKind::Immediate32to64 | OpKind::Immediate8_2nd => true,
        _ => false,
    })
}

/// Native wrapper: load the registers from CODE+0x8000, run the bytes, store them to CODE+0x9000.
fn native(buf: *mut u8, body: &[u8], regs: &[u64; 16], xmm: &[[u8; 16]; 16]) -> ([u64; 16], [[u8; 16]; 16]) {
    let mut c: Vec<u8> = vec![0x53, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57];
    let gpr = |c: &mut Vec<u8>, op: u8, r: usize, at: usize| {
        let end = CODE + c.len() + 7;
        c.extend_from_slice(&[0x48 | ((r as u8 >> 3) << 2), op, 0x05 | ((r as u8 & 7) << 3)]);
        c.extend_from_slice(&((at as i64 - end as i64) as i32).to_le_bytes());
    };
    let vec = |c: &mut Vec<u8>, op: u8, r: usize, at: usize| {
        let end = CODE + c.len() + 8;
        c.extend_from_slice(&[0x40 | ((r as u8 >> 3) << 2), 0x0f, op, 0x05 | ((r as u8 & 7) << 3)]);
        c.extend_from_slice(&((at as i64 - end as i64) as i32).to_le_bytes());
    };
    for r in 0..16 {
        vec(&mut c, 0x10, r, CODE + 0x8100 + r * 16);
    }
    for r in (0..16).filter(|&r| r != 4) {
        gpr(&mut c, 0x8b, r, CODE + 0x8000 + r * 8);
    }
    c.extend_from_slice(body);
    c.push(0xfc); // CLD: even a snippet ending with STD must return with the ABI direction flag clear.
    for r in (0..16).filter(|&r| r != 4) {
        gpr(&mut c, 0x89, r, CODE + 0x9000 + r * 8);
    }
    for r in 0..16 {
        vec(&mut c, 0x11, r, CODE + 0x9100 + r * 16);
    }
    c.extend_from_slice(&[0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5d, 0x5b, 0xc3]);
    assert!(c.len() < 0x7000);
    unsafe {
        core::ptr::copy_nonoverlapping(c.as_ptr(), buf, c.len());
        core::ptr::copy_nonoverlapping(regs.as_ptr(), buf.add(0x8000) as *mut u64, 16);
        core::ptr::copy_nonoverlapping(xmm.as_ptr(), buf.add(0x8100) as *mut [u8; 16], 16);
        let f: extern "C" fn() = core::mem::transmute(buf);
        f();
        let mut g = *(buf.add(0x9000) as *const [u64; 16]);
        g[4] = regs[4];
        (g, *(buf.add(0x9100) as *const [[u8; 16]; 16]))
    }
}

fn run_jit(arena: &crate::arena::WxArena, d: &DecodedFunction, regs: &[u64; 16], xmm: &[[u8; 16]; 16]) -> Result<([u64; 16], [[u8; 16]; 16]), String> {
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

#[test]
fn mmx_forms_stop_without_breaking_pretranslation() {
    for (bytes, mmx) in [
        (&[0x0f, 0xc4, 0xc0, 1, 0xc3][..], true),        // pinsrw mm0, eax, 1
        (&[0x0f, 0xc5, 0xc0, 1, 0xc3][..], true),        // pextrw eax, mm0, 1
        (&[0x66, 0x0f, 0xc4, 0xc0, 1, 0xc3][..], false), // pinsrw xmm0, eax, 1
    ] {
        let lo = CODE as u64;
        let hi = lo + bytes.len() as u64;
        let mut dec = Decoder::with_ip(64, bytes, lo, DecoderOptions::NONE);
        let d = DecodedFunction {
            entry: lo, bound_lo: lo, bound_hi: hi, instructions: dec.iter().map(|i| (i.ip(), i)).collect(),
            block_starts: BTreeSet::from([lo]), switches: HashMap::new(), tails: Default::default(), code_lo: lo, code_hi: hi,
        };
        let code = lower::compile_function_for_isa(&d, 0, true, lower::aarch64_android_isa(), true).unwrap();
        assert_eq!(code.relocs.iter().any(|&(_, id)| id == crate::memory::HelperId::Unsupported as u16), mmx);
    }
}

#[test]
fn game_code_matches_the_processor() {
    let Ok(path) = std::env::var("MEW_EXE") else { return };
    let (_, img) = crate::pretranslate::map_file(&std::fs::read(path).unwrap()).unwrap();
    let pe = unsafe { MappedPe::from_memory(0x1_4000_0000, img.as_ptr(), img.len()) };
    let buf = unsafe {
        libc::mmap(CODE as *mut _, 0x10000, libc::PROT_READ | libc::PROT_WRITE | libc::PROT_EXEC,
            libc::MAP_PRIVATE | libc::MAP_ANONYMOUS | libc::MAP_FIXED_NOREPLACE, -1, 0)
    } as *mut u8;
    assert_eq!(buf as usize, CODE);
    let arena = crate::arena::WxArena::new();
    let mut rng = Rng(0x9e37_79b9_7f4a_7c15);
    let want: usize = std::env::var("MEW_SNIPPETS").ok().and_then(|v| v.parse().ok()).unwrap_or(20000);
    let hard = std::env::var("MEW_HARD").is_ok();
    let (mut done, mut bad) = (0, 0);
    let mut kinds: BTreeMap<String, usize> = BTreeMap::new();
    let mut guilty: BTreeMap<String, usize> = BTreeMap::new();
    let mut missing: BTreeMap<String, usize> = BTreeMap::new();
    while done < want {
        let (lo, hi) = pe.pdata[(rng.next() % pe.pdata.len() as u64) as usize];
        // a random piece of the function, only with the instructions that need nothing but registers
        let bytes = pe.slice_from(lo, (hi - lo) as usize).unwrap();
        let mut dec = Decoder::with_ip(64, bytes, lo, DecoderOptions::NONE);
        let all: Vec<Instruction> = dec.iter().filter(usable).collect();
        if all.len() < 4 {
            continue;
        }
        let n = 3 + (rng.next() % 20) as usize;
        let at = (rng.next() % all.len() as u64) as usize;
        let mut body = Vec::new();
        for ins in all.iter().skip(at).take(n) {
            let o = (ins.ip() - lo) as usize;
            body.extend_from_slice(&bytes[o..o + ins.len()]);
        }
        // picking instructions can leave a flag read after an instruction that leaves it undefined: not real code
        let mut undef = 0;
        let mut ok = true;
        for ins in all.iter().skip(at).take(n) {
            ok &= ins.rflags_read() & undef == 0;
            undef = (undef & !(ins.rflags_written() | ins.rflags_cleared() | ins.rflags_set())) | ins.rflags_undefined();
        }
        if !ok {
            continue;
        }
        let float = |rng: &mut Rng| ((rng.next() % 4000) as f64 - 2000.0) / 16.0;
        let regs: [u64; 16] = core::array::from_fn(|_| match rng.next() % 4 {
            0 => rng.next(),
            1 => rng.next() % 64,
            2 => (rng.next() as i32) as i64 as u64,
            _ => rng.next() & 0xffff_ffff,
        });
        let xmm: [[u8; 16]; 16] = core::array::from_fn(|i| {
            let mut v = [0u8; 16];
            for k in 0..4 {
                v[k * 4..k * 4 + 4].copy_from_slice(&(float(&mut rng) as f32).to_le_bytes());
            }
            if i % 2 == 1 {
                for k in 0..2 {
                    v[k * 8..k * 8 + 8].copy_from_slice(&float(&mut rng).to_le_bytes());
                }
            }
            // MEW_HARD=1: also the values the two processors treat most differently
            if hard && rng.next() % 3 == 0 {
                const F: [f32; 12] = [f32::NAN, f32::INFINITY, f32::NEG_INFINITY, -0.0, 0.0, 2147483648.0, -2147483648.0, 3e9, -3e9, 1e-40, 0.5, -2.5];
                const D: [f64; 12] = [f64::NAN, f64::INFINITY, f64::NEG_INFINITY, -0.0, 0.0, 2147483648.0, -2147483649.0, 9.3e18, -9.3e18, 1e-310, 1e300, -2.5];
                match rng.next() % 3 {
                    0 => (0..4).for_each(|k| v[k * 4..k * 4 + 4].copy_from_slice(&F[(rng.next() % 12) as usize].to_le_bytes())),
                    1 => (0..2).for_each(|k| v[k * 8..k * 8 + 8].copy_from_slice(&D[(rng.next() % 12) as usize].to_le_bytes())),
                    _ => (0..2).for_each(|k| v[k * 8..k * 8 + 8].copy_from_slice(&rng.next().to_le_bytes())),
                }
            }
            v
        });
        let check = |body: &[u8]| -> Result<Result<(), String>, String> {
            let mut full = body.to_vec();
            full.push(0xc3);
            let mut dec = Decoder::with_ip(64, &full, lo, DecoderOptions::NONE);
            let ins: BTreeMap<u64, Instruction> = dec.iter().map(|i| (i.ip(), i)).collect();
            let d = DecodedFunction {
                entry: lo, bound_lo: lo, bound_hi: lo + full.len() as u64, instructions: ins, block_starts: BTreeSet::from([lo]),
                switches: HashMap::new(), tails: Default::default(), code_lo: pe.code_lo, code_hi: pe.code_hi,
            };
            let a = native(buf, body, &regs, &xmm);
            let b = run_jit(&arena, &d, &regs, &xmm)?;
            for i in 0..16 {
                if a.0[i] != b.0[i] {
                    return Ok(Err(format!("r{i}: {:x} / {:x}", a.0[i], b.0[i])));
                }
                // which NaN an operation gives is not defined the same way on every processor
                let same = a.1[i] == b.1[i] || {
                    let f = |v: &[u8; 16], k: usize| f32::from_le_bytes(v[k * 4..k * 4 + 4].try_into().unwrap());
                    let g = |v: &[u8; 16], k: usize| f64::from_le_bytes(v[k * 8..k * 8 + 8].try_into().unwrap());
                    (0..4).all(|k| f(&a.1[i], k).to_bits() == f(&b.1[i], k).to_bits() || (f(&a.1[i], k).is_nan() && f(&b.1[i], k).is_nan()))
                        || (0..2).all(|k| g(&a.1[i], k).to_bits() == g(&b.1[i], k).to_bits() || (g(&a.1[i], k).is_nan() && g(&b.1[i], k).is_nan()))
                };
                if !same {
                    return Ok(Err(format!("xmm{i}: {:02x?} / {:02x?}", a.1[i], b.1[i])));
                }
            }
            Ok(Ok(()))
        };
        let list = |body: &[u8]| Decoder::with_ip(64, body, lo, DecoderOptions::NONE).iter().map(|i| format!("{:?}", i.code())).collect::<Vec<_>>();
        for k in list(&body) {
            *kinds.entry(k).or_default() += 1;
        }
        match check(&body) {
            Ok(Ok(())) => {}
            Ok(Err(_)) => {
                bad += 1;
                // shrink it: drop instructions while it still fails
                let mut b = body.clone();
                loop {
                    let ins: Vec<Instruction> = Decoder::with_ip(64, &b, lo, DecoderOptions::NONE).iter().collect();
                    let smaller = (0..ins.len()).find_map(|k| {
                        let o = (ins[k].ip() - lo) as usize;
                        let mut s = b.clone();
                        s.drain(o..o + ins[k].len());
                        (!s.is_empty() && matches!(check(&s), Ok(Err(_)))).then_some(s)
                    });
                    match smaller {
                        Some(s) => b = s,
                        None => break,
                    }
                }
                let what = list(&b).join(" + ");
                let e = guilty.entry(what.clone()).or_default();
                *e += 1;
                if *e == 1 && guilty.len() <= 40 {
                    eprintln!("{what}\n    processor / JIT: {}", check(&b).unwrap().unwrap_err());
                }
            }
            Err(e) if e.starts_with("rc=3") => {
                // an instruction the JIT does not have: it stops there with the address
                let pc = u64::from_str_radix(e.rsplit('=').next().unwrap(), 16).unwrap();
                let at = (pc - lo) as usize;
                let i = Decoder::with_ip(64, &body[at..], pc, DecoderOptions::NONE).decode();
                *missing.entry(format!("{:?}", i.code())).or_default() += 1;
            }
            Err(e) => panic!("{e}: {:?}", list(&body)),
        }
        done += 1;
    }
    eprintln!("{done} snippets, {} kinds of instruction, {bad} different", kinds.len());
    for (k, n) in &guilty {
        eprintln!("{n:6} {k}");
    }
    eprintln!("not supported: {missing:?}");
    assert_eq!(bad, 0);
}

/// Every function of the game goes through the ARM64 backend. Prints time and size. `MEW_CACHE=dir` keeps the cache file
/// there, for `functest.rs` under an emulator.
#[test]
fn whole_game_translates() {
    let Ok(path) = std::env::var("MEW_EXE") else { return };
    let (base, img) = crate::pretranslate::map_file(&std::fs::read(path).unwrap()).unwrap();
    let pe = unsafe { MappedPe::from_memory(base, img.as_ptr(), img.len()) };
    let keep = std::env::var("MEW_CACHE").ok();
    let dir = keep.as_ref().map_or(std::env::temp_dir().join("mewjit-test"), |d| d.into());
    let threads = std::env::var("MEW_THREADS").ok().and_then(|v| v.parse().ok()).unwrap_or(8);
    let t0 = std::time::Instant::now();
    let o = crate::pretranslate::run(&pe, &crate::code_sha16(&pe), &dir, threads, lower::aarch64_android_isa(), &|_, _| true).unwrap();
    eprintln!("{} functions, {} failed, {} MB of code, {:.1} s with {threads} threads", o.functions, o.failed, o.code_bytes >> 20, t0.elapsed().as_secs_f32());
    if keep.is_none() {
        let _ = std::fs::remove_dir_all(dir);
    }
    assert!(o.failed * 1000 < o.functions);
}

/// No function of the game reads a flag before setting it: what lets a jump to another function drop them.
#[test]
fn no_function_expects_flags() {
    let Ok(path) = std::env::var("MEW_EXE") else { return };
    let (base, img) = crate::pretranslate::map_file(&std::fs::read(path).unwrap()).unwrap();
    let pe = unsafe { MappedPe::from_memory(base, img.as_ptr(), img.len()) };
    let seeds = crate::pretranslate::seeds(&pe);
    let mut starts: BTreeSet<u64> = seeds.iter().copied().collect();
    let mut tails = 0;
    for &va in &seeds {
        let Ok(d) = crate::decoder::decode_function(&pe, va, 0) else { continue };
        tails += d.tails.len();
        starts.extend(&d.tails);
    }
    let mut readers = Vec::new();
    for &va in &starts {
        // a fragment of a function is not a function
        if pe.pdata_range_for(va).is_some() && !pe.starts_function(va) {
            continue;
        }
        let (mut pc, mut set) = (va, 0u32);
        for _ in 0..200 {
            let at = (pc - base) as usize;
            let i = Decoder::with_ip(64, &img[at..(at + 15).min(img.len())], pc, DecoderOptions::NONE).decode();
            if i.is_invalid() || i.mnemonic() == Mnemonic::Int3 {
                break;
            }
            // DF always crosses
            if i.rflags_read() & !iced_x86::RflagsBits::DF & !set != 0 {
                readers.push((va, i.to_string()));
                break;
            }
            set |= i.rflags_modified();
            pc = match i.flow_control() {
                FlowControl::Next => i.next_ip(),
                FlowControl::UnconditionalBranch if i.op0_kind() == OpKind::NearBranch64 => i.near_branch_target(),
                _ => break,
            };
        }
    }
    eprintln!("{} functions, {tails} jumps to another one", starts.len());
    for (va, i) in readers.iter().take(20) {
        eprintln!("{va:x} {i}");
    }
    assert!(tails > 1000 && readers.is_empty());
}
