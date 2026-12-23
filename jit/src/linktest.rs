//! Calls and jumps between functions, on a small PE made here: which ones go straight to the callee, and what the
//! callee and the caller may count on. Every test runs in a forked child: the engine is one per process.

use crate::cache::{cache_path, FullWriter};
use crate::cpu::*;
use crate::decoder::{decode_function, MappedPe};
use crate::functest::MAP_FIXED_NOREPLACE;
use crate::{link, lower};
use core::ffi::c_void;
use std::ffi::CString;

const BASE: u64 = 0x1_4000_0000;
const TEXT: usize = 0x1000;
const SIZE: usize = 0x4000;
const BACK: u64 = 0x1234;

#[derive(Clone, Copy)]
enum Kind {
    Normal,
    Eh,
    /// A fragment of the function with this index, as MSVC splits them.
    PartOf(usize),
}

/// Function `i` starts at `va(i)`.
fn va(i: usize) -> u64 {
    BASE + (TEXT + i * 0x40) as u64
}

fn toy(funcs: &[(Kind, Vec<u8>)]) -> Vec<u8> {
    let mut m = vec![0u8; SIZE];
    let mut put = |o: usize, b: &[u8]| m[o..o + b.len()].copy_from_slice(b);
    let (pe, opt, pdata, unw) = (0x80usize, 0x80 + 24, 0x2000usize, 0x3000usize);
    put(0, b"MZ");
    put(0x3c, &(pe as u32).to_le_bytes());
    put(pe, b"PE\0\0");
    put(pe + 6, &1u16.to_le_bytes());
    put(pe + 20, &240u16.to_le_bytes());
    put(opt, &0x20bu16.to_le_bytes());
    put(opt + 112 + 24, &(pdata as u32).to_le_bytes());
    put(opt + 112 + 28, &((funcs.len() * 12) as u32).to_le_bytes());
    let sec = opt + 240;
    put(sec + 8, &0x1000u32.to_le_bytes());
    put(sec + 12, &(TEXT as u32).to_le_bytes());
    put(sec + 36, &0x6000_0020u32.to_le_bytes());
    for (i, (kind, code)) in funcs.iter().enumerate() {
        let at = TEXT + i * 0x40;
        assert!(code.len() <= 0x40);
        put(at, code);
        let rf = [at as u32, (at + code.len()) as u32, (unw + i * 32) as u32];
        put(pdata + i * 12, &rf.map(u32::to_le_bytes).concat());
        let flags: u8 = match kind { Kind::Normal => 0, Kind::Eh => 1, Kind::PartOf(_) => 4 };
        put(unw + i * 32, &[1 | flags << 3, 0, 0, 0]);
        if let Kind::PartOf(p) = kind {
            put(unw + i * 32 + 4, &((TEXT + p * 0x40) as u32).to_le_bytes());
        }
    }
    m
}

/// `op` (e8 call, e9 jmp) at offset `at` of function `i`, to function `to`.
fn near(op: u8, i: usize, at: usize, to: usize) -> Vec<u8> {
    let d = va(to) as i64 - (va(i) as i64 + at as i64 + 5);
    [vec![op], (d as i32).to_le_bytes().to_vec()].concat()
}
fn code(parts: &[&[u8]]) -> Vec<u8> {
    parts.concat()
}
const RET: &[u8] = &[0xc3];
/// `sub rsp,28h` and `add rsp,28h; ret`
const SUB: &[u8] = &[0x48, 0x83, 0xec, 0x28];
const ADD_RET: &[u8] = &[0x48, 0x83, 0xc4, 0x28, 0xc3];
/// `mov eax, n`
fn eax(n: u32) -> Vec<u8> {
    [vec![0xb8], n.to_le_bytes().to_vec()].concat()
}

fn in_child(f: impl FnOnce()) {
    unsafe {
        let pid = libc::fork();
        if pid == 0 {
            let ok = std::panic::catch_unwind(std::panic::AssertUnwindSafe(f)).is_ok();
            libc::_exit(if ok { 0 } else { 1 });
        }
        let mut st = 0;
        libc::waitpid(pid, &mut st, 0);
        assert_eq!(st, 0, "the child failed");
    }
}

extern "C" fn host(c: *mut SeCpu, target: u64) -> i32 {
    unsafe {
        let c = &mut *c;
        c.r[0] = 0xd15 << 32 | (target & 0xffff);
        c.rip = *(c.r[4] as *const u64);
        c.r[4] += 8;
    }
    SE_OK
}

struct Toy {
    img: &'static [u8],
    dir: std::path::PathBuf,
}
impl Toy {
    /// Translate the functions `only` (all if empty) to a cache file.
    fn new(funcs: &[(Kind, Vec<u8>)], only: &[usize]) -> Self {
        let img: &'static [u8] = Box::leak(toy(funcs).into_boxed_slice());
        let dir = std::env::temp_dir().join(format!("mewjit-link-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let pe = unsafe { MappedPe::from_memory(BASE, img.as_ptr(), img.len()) };
        let sha = crate::code_sha16(&pe);
        if only.is_empty() {
            crate::pretranslate::run(&pe, &sha, &dir, 1, lower::host_isa(), &|_, _| true).unwrap();
        } else {
            let mut w = FullWriter::create(&dir, &sha, img.len() as u64).unwrap();
            for &i in only {
                let d = decode_function(&pe, va(i), 0).unwrap();
                w.add(va(i), 0, &lower::compile_function_for_isa(&d, 0, true, lower::host_isa(), true).unwrap()).unwrap();
            }
            w.finish().unwrap();
        }
        Toy { img, dir }
    }
    fn load(&self) -> u64 {
        let dir = CString::new(self.dir.to_str().unwrap()).unwrap();
        unsafe { assert_eq!(crate::w64_jit_init(BASE, self.img.as_ptr(), self.img.len(), dir.as_ptr()), 0) };
        let _ = std::fs::remove_dir_all(&self.dir);
        let mut n = 0;
        crate::w64_jit_stats(core::ptr::null_mut(), &mut n);
        n
    }
}
fn run(i: usize, set: impl FnOnce(&mut SeCpu)) -> Box<SeCpu> {
    let stack = Box::leak(vec![0u64; 512].into_boxed_slice());
    let mut c: Box<SeCpu> = unsafe { Box::new(core::mem::zeroed()) };
    stack[400] = BACK;
    c.r[4] = &stack[400] as *const u64 as u64;
    c.mxcsr = 0x1f80;
    c.flags = 2;
    c.call_limit = 100;
    c.dispatch = Some(host);
    c.call_table = crate::w64_jit_call_table();
    set(&mut c);
    let rc = unsafe { crate::w64_jit_call(&mut *c, va(i)) };
    assert_eq!((rc, c.rip, c.r[4]), (SE_OK, BACK, &stack[401] as *const u64 as u64));
    c
}
/// Caller: `sub rsp,28h; call f1; add rsp,28h; ret`
fn caller() -> Vec<u8> {
    code(&[SUB, &near(0xe8, 0, 4, 1), ADD_RET])
}

#[test]
fn tail_to_another_function_drops_flags() {
    in_child(|| {
        // cmp ecx,edx; jmp f1
        let t = Toy::new(&[(Kind::Normal, code(&[&[0x39, 0xd1], &near(0xe9, 0, 2, 1)])), (Kind::Normal, code(&[&eax(7), RET]))], &[]);
        t.load();
        let c = run(0, |c| c.flags = 0xf0f0);
        assert_eq!((c.r[0], c.flags), (7, 0xf0f0));
    });
}

#[test]
fn jump_to_a_fragment_keeps_flags() {
    in_child(|| {
        // cmp ecx,edx; jmp f2 (part of f0) / f2: mov eax,0; sete al; ret
        let part = code(&[&eax(0), &[0x0f, 0x94, 0xc0], RET]);
        let t = Toy::new(&[(Kind::Normal, code(&[&[0x39, 0xd1], &near(0xe9, 0, 2, 2)])), (Kind::Normal, RET.to_vec()), (Kind::PartOf(0), part)], &[]);
        t.load();
        assert_eq!(run(0, |c| (c.r[1], c.r[2]) = (5, 5)).r[0], 1);
        assert_eq!(run(0, |c| (c.r[1], c.r[2]) = (5, 6)).r[0], 0);
    });
}

#[test]
fn direct_call_reaches_the_callee() {
    in_child(|| {
        let t = Toy::new(&[(Kind::Normal, caller()), (Kind::Normal, code(&[&eax(7), RET]))], &[]);
        assert_eq!(t.load(), 2);
        assert_eq!(run(0, |_| ()).r[0], 7);
        assert_eq!(link::counts(), (1, 0));
    });
}

#[test]
fn native_replacement_wins() {
    extern "C" fn native(c: *mut SeCpu) -> i32 {
        host(c, 0x99)
    }
    in_child(|| {
        let t = Toy::new(&[(Kind::Normal, caller()), (Kind::Normal, code(&[&eax(7), RET]))], &[]);
        unsafe {
            crate::w64_jit_no_direct(va(1));
            t.load();
            assert!(!crate::w64_jit_native(va(1), native).is_null());
            assert!(crate::w64_jit_native(va(0), native).is_null(), "a function that calls may reach directly was replaced");
        }
        assert_eq!(run(0, |_| ()).r[0] & 0xffff, 0x99);
        assert_eq!(link::counts(), (0, 1));
    });
}

#[test]
fn callee_with_landing_pads_goes_through_the_hook() {
    extern "C" fn eh(c: *mut SeCpu, at: u64, f: SeNtFn64) -> i32 {
        let rc = f(c);
        unsafe { (*c).r[3] = at };
        rc
    }
    in_child(|| {
        let t = Toy::new(&[(Kind::Normal, caller()), (Kind::Eh, code(&[&eax(7), RET]))], &[]);
        unsafe { crate::w64_jit_set_eh_hook(eh as *mut c_void) };
        t.load();
        let c = run(0, |_| ());
        assert_eq!((c.r[0], c.r[3]), (7, va(1)));
    });
}

#[test]
fn callee_missing_from_the_cache_is_translated() {
    in_child(|| {
        let t = Toy::new(&[(Kind::Normal, caller()), (Kind::Normal, code(&[&eax(7), RET]))], &[0]);
        assert_eq!(t.load(), 1);
        assert_eq!(run(0, |_| ()).r[0], 7);
        assert_eq!(run(0, |_| ()).r[0], 7);
        assert_eq!(link::counts(), (0, 1));
    });
}

#[test]
fn skipped_function_runs_on_the_host() {
    in_child(|| {
        let t = Toy::new(&[(Kind::Normal, caller()), (Kind::Normal, code(&[&eax(7), RET]))], &[]);
        unsafe { crate::w64_jit_skip_va(va(1)) };
        t.load();
        assert_eq!(run(0, |_| ()).r[0], 0xd15 << 32 | (va(1) & 0xffff));
    });
}

#[test]
fn callee_that_jumps_away_still_returns() {
    in_child(|| {
        // f1: jmp [rip+x] to an address outside the image: the call is finished by the helper
        let f1 = code(&[&[0xff, 0x25, 0, 0, 0, 0], &0xe5e3_0008u64.to_le_bytes()]);
        let t = Toy::new(&[(Kind::Normal, caller()), (Kind::Normal, f1)], &[]);
        // the program reads its memory at its own address
        unsafe {
            let p = libc::mmap(BASE as *mut _, SIZE, libc::PROT_READ | libc::PROT_WRITE, libc::MAP_PRIVATE | libc::MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
            assert_eq!(p as u64, BASE);
            core::ptr::copy_nonoverlapping(t.img.as_ptr(), p as *mut u8, SIZE);
        }
        t.load();
        assert_eq!(run(0, |_| ()).r[0], 0xd15 << 32 | 8);
    });
}

#[test]
fn cache_of_another_version_is_not_loaded() {
    in_child(|| {
        let t = Toy::new(&[(Kind::Normal, code(&[&eax(7), RET]))], &[]);
        let pe = unsafe { MappedPe::from_memory(BASE, t.img.as_ptr(), t.img.len()) };
        let p = cache_path(&t.dir, &crate::code_sha16(&pe));
        let mut b = std::fs::read(&p).unwrap();
        b[8] = 4;
        std::fs::write(&p, b).unwrap();
        assert_eq!(t.load(), 0);
        assert_eq!(run(0, |_| ()).r[0], 7);
    });
}

/// Encodings checked against the assembler of the NDK.
#[test]
fn arm64_encodings() {
    assert_eq!(link::arm64_bl(0x1000, 0x1000), Some(0x9400_0000));
    assert_eq!(link::arm64_bl(0x1000, 0x2000), Some(0x9400_0400));
    assert_eq!(link::arm64_bl(0x2000, 0x1000), Some(0x97ff_fc00));
    assert_eq!(link::arm64_bl(0, 1 << 27), None);
    assert_eq!(link::arm64_bl(0, (1 << 27) - 4), Some(0x95ff_ffff));
    assert_eq!(link::arm64_bl(1 << 27, 0), Some(0x9600_0000));
    // movz x1,#0x5678; movk x1,#0x4012,lsl 16; movk x1,#1,lsl 32; ldr x16,[x0,#6688]; movz x17,#0x2b38; movk x17,#9,lsl 16;
    // ldr x16,[x16,x17]; br x16
    assert_eq!(link::arm64_stub(0x1_4012_5678, 0x9_2b38),
        [0xd28a_cf01, 0xf2a8_0241, 0xf2c0_0021, 0xf94d_1010, 0xd285_6711, 0xf2a0_0131, 0xf871_6a10, 0xd61f_0200]);
}

/// Every condition after `cmp`, `sub`, `test` and `ucomiss` of every width, as `setcc` and as a jump.
#[test]
fn conditions_after_a_comparison() {
    let sizes: [(u32, &[u8], bool); 4] = [(1, &[], true), (2, &[0x66], false), (4, &[], false), (8, &[0x48], false)];
    let mut ops: Vec<(char, u32, Vec<u8>)> = vec![('f', 4, vec![0x0f, 0x2e, 0xc1])];
    for (w, prefix, byte) in sizes {
        for (name, op) in [('-', 0x39u8), ('-', 0x29), ('&', 0x85)] {
            ops.push((name, w, [prefix, &[op - byte as u8, 0xd1]].concat()));
        }
    }
    let ints = [0u64, 1, 4, 5, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0x7fff_ffff, 0x8000_0000, 0xffff_ffff, 1 << 63, u64::MAX >> 1, u64::MAX, 0x1_0000_0004];
    let floats = [0f32, -0.0, 1.0, -1.0, f32::INFINITY, f32::NEG_INFINITY, f32::NAN].map(|f| f.to_bits() as u64);
    for (name, w, op) in ops {
        in_child(|| {
            // xor r8d,r8d; op; setcc al; jcc over; mov r8b,1; ret
            let f = |cc: u8| (Kind::Normal, code(&[&[0x45, 0x31, 0xc0], &op, &[0x0f, 0x90 | cc, 0xc0, 0x70 | cc, 3, 0x41, 0xb0, 1, 0xc3]]));
            Toy::new(&(0..16).map(f).collect::<Vec<_>>(), &[]).load();
            let vals: &[u64] = if name == 'f' { &floats } else { &ints };
            for (&a, &b) in vals.iter().flat_map(|a| vals.iter().map(move |b| (a, b))) {
                let bits = w * 8;
                let mask = u64::MAX >> (64 - bits);
                let sx = |v: u64| ((v << (64 - bits)) as i64) >> (64 - bits);
                let (cf, zf, sf, of, pf);
                if name == 'f' {
                    let (x, y) = (f32::from_bits(a as u32), f32::from_bits(b as u32));
                    pf = x.is_nan() || y.is_nan();
                    (cf, zf, sf, of) = (pf || x < y, pf || x == y, false, false);
                } else {
                    let r = if name == '-' { a.wrapping_sub(b) } else { a & b } & mask;
                    (zf, sf, pf) = (r == 0, sx(r) < 0, (r as u8).count_ones() % 2 == 0);
                    cf = name == '-' && a & mask < b & mask;
                    of = name == '-' && (sx(a) as i128 - sx(b) as i128) != sx(r) as i128;
                }
                for cc in 0..16usize {
                    let on = [of, cf, zf, cf || zf, sf, pf, sf != of, sf != of || zf][cc / 2] != (cc % 2 == 1);
                    let c = run(cc, |c| {
                        (c.r[1], c.r[2]) = (a, b);
                        for (i, v) in [a, b].iter().enumerate() {
                            c.xmm[i][..8].copy_from_slice(&v.to_le_bytes());
                        }
                    });
                    assert_eq!((c.r[0] & 0xff, c.r[8]), (on as u64, !on as u64), "{name}{w} cc {cc} {a:x} {b:x}");
                }
            }
        });
    }
}

/// `cmp` and its jump are a compare and a conditional branch on ARM64 too.
#[test]
fn comparison_and_jump_are_short() {
    let len = |ops: &[u8]| {
        let img: &'static [u8] = Box::leak(toy(&[(Kind::Normal, ops.to_vec())]).into_boxed_slice());
        let pe = unsafe { MappedPe::from_memory(BASE, img.as_ptr(), img.len()) };
        let d = decode_function(&pe, va(0), 0).unwrap();
        lower::compile_function_for_isa(&d, 0, true, lower::aarch64_android_isa(), true).unwrap().bytes.len() / 4
    };
    // op; jcc over; mov r8b,1; ret
    let f = |op: &[u8], cc: u8| len(&code(&[op, &[0x70 | cc, 3, 0x41, 0xb0, 1, 0xc3]]));
    let (cmp, test, ucomiss) = (&[0x39u8, 0xd1][..], &[0x85u8, 0xd1][..], &[0x0fu8, 0x2e, 0xc1][..]);
    let eq = f(cmp, 4);
    let all: Vec<_> = [2u8, 3, 6, 7, 12, 13, 14, 15].iter().map(|&cc| (cc, f(cmp, cc), f(test, cc))).collect();
    let fp: Vec<_> = [2u8, 3, 6, 7].iter().map(|&cc| (cc, f(ucomiss, cc))).collect();
    println!("je: {eq}; cmp and test: {all:?}; ucomiss: {fp:?}");
    assert!(all.iter().all(|&(_, c, t)| c <= eq + 1 && t <= eq + 1) && fp.iter().all(|&(_, n)| n <= eq + 1));
}
