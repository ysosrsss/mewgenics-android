//! Differential test of whole functions: thousands of functions of the real program, with everything they call, run
//! natively and through the JIT from the same registers and memory, and must leave the same registers and memory. The
//! translated side goes the way of the app: the whole program translated to a cache file, which `w64_jit_init` loads.
//! With `MEW_GOLD=file` an x86-64 run also writes what the processor left, and an ARM64 run (under qemu-user) compares
//! with that instead.
//! Needs an x86-64 host (or that file) and `MEW_EXE=/path/to/Mewgenics.exe`; without it the test does nothing.
//! Run it with `--test-threads=1`: every run is a forked child, because most functions of a game that is not running
//! end in a crash. Those are skipped; what the processor completes, the JIT must complete too, with the same result.

use crate::cpu::*;
use crate::decoder::MappedPe;
use std::ffi::CString;

const BASE: u64 = 0x1_4000_0000;
/// Not in the `libc` crate for Android.
pub const MAP_FIXED_NOREPLACE: i32 = 0x10_0000;
/// Shared page with the registers in and out, below 4 GB so that the machine code can name it.
const CTX: usize = 0x3100_0000;
/// Return address of the function under test: `jmp [0x31000708]`, to `mew_test_back`.
const BACK: u64 = 0x3100_0780;
const OUT: usize = CTX + 0x800;
const ARGS: usize = 0x3200_0000;
const ARGS_LEN: usize = 0x20000;
const STACK: usize = 0x3300_0000;
const STACK_LEN: usize = 0x100000;
const RSP: usize = STACK + STACK_LEN - 0x2008;

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u64 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        self.0
    }
}

#[cfg(target_arch = "x86_64")]
core::arch::global_asm!(
    ".globl mew_test_native",
    "mew_test_native:", // rdi = function; the registers come from CTX and go to OUT; never returns
    "mov rax, rdi",
    "mov [0x31000700], rax",
    "movups xmm0, [0x31000100]", "movups xmm1, [0x31000110]", "movups xmm2, [0x31000120]", "movups xmm3, [0x31000130]",
    "movups xmm4, [0x31000140]", "movups xmm5, [0x31000150]", "movups xmm6, [0x31000160]", "movups xmm7, [0x31000170]",
    "movups xmm8, [0x31000180]", "movups xmm9, [0x31000190]", "movups xmm10, [0x310001a0]", "movups xmm11, [0x310001b0]",
    "movups xmm12, [0x310001c0]", "movups xmm13, [0x310001d0]", "movups xmm14, [0x310001e0]", "movups xmm15, [0x310001f0]",
    "mov rsp, [0x31000020]",
    "lea rax, [rip + mew_test_back]",
    "mov [0x31000708], rax",
    "mov qword ptr [rsp], 0x31000780",
    "mov rax, [0x31000000]", "mov rcx, [0x31000008]", "mov rdx, [0x31000010]", "mov rbx, [0x31000018]",
    "mov rbp, [0x31000028]", "mov rsi, [0x31000030]", "mov rdi, [0x31000038]",
    "mov r8, [0x31000040]", "mov r9, [0x31000048]", "mov r10, [0x31000050]", "mov r11, [0x31000058]",
    "mov r12, [0x31000060]", "mov r13, [0x31000068]", "mov r14, [0x31000070]", "mov r15, [0x31000078]",
    "jmp qword ptr [0x31000700]",
    ".globl mew_test_back",
    "mew_test_back:",
    "mov [0x31000800], rax", "mov [0x31000808], rcx", "mov [0x31000810], rdx", "mov [0x31000818], rbx",
    "mov [0x31000820], rsp", "mov [0x31000828], rbp", "mov [0x31000830], rsi", "mov [0x31000838], rdi",
    "mov [0x31000840], r8", "mov [0x31000848], r9", "mov [0x31000850], r10", "mov [0x31000858], r11",
    "mov [0x31000860], r12", "mov [0x31000868], r13", "mov [0x31000870], r14", "mov [0x31000878], r15",
    "movups [0x31000900], xmm0", "movups [0x31000910], xmm1", "movups [0x31000920], xmm2", "movups [0x31000930], xmm3",
    "movups [0x31000940], xmm4", "movups [0x31000950], xmm5", "movups [0x31000960], xmm6", "movups [0x31000970], xmm7",
    "movups [0x31000980], xmm8", "movups [0x31000990], xmm9", "movups [0x310009a0], xmm10", "movups [0x310009b0], xmm11",
    "movups [0x310009c0], xmm12", "movups [0x310009d0], xmm13", "movups [0x310009e0], xmm14", "movups [0x310009f0], xmm15",
    "and rsp, -16",
    "call {done}",
    done = sym native_done,
);
#[cfg(target_arch = "x86_64")]
extern "C" {
    fn mew_test_native(f: u64) -> !;
}
#[cfg(not(target_arch = "x86_64"))]
unsafe fn mew_test_native(_: u64) -> ! {
    libc::_exit(8)
}

/// What a run leaves: 16 GPR, 16 XMM and a hash of the memory it could reach.
#[repr(C)]
#[derive(Clone, Copy, PartialEq)]
struct Left {
    r: [u64; 16],
    _gap: [u64; 16],
    x: [[u8; 16]; 16],
    mem: u64,
    ok: u64,
}

/// Functions that do not end like on the processor, for reasons older than this test: 0.4.3 leaves exactly the same as
/// today's translator on the same data, on x86-64 and ARM64. Some ask `cpuid`, which the port answers its own way; on
/// ARM64 some differ in the sign of a NaN. The last two only show it because they call one of the others. Printed, but
/// not a failure.
const KNOWN: [u64; 32] = [
    0x14079d990, 0x1409b1600, 0x1409b1630, 0x1409b1750, 0x1409b4d70, 0x140a07c70, 0x140a787e0, 0x140a82c40,
    0x140bfa670, 0x140bfaa50, 0x140bfad90, 0x140c3d3d0, 0x140c403e0, 0x140c40560, 0x140cef430, 0x140d3e920,
    0x140d5e190, 0x140d740b0, 0x140d7414c, 0x140d7416c, 0x140d74990, 0x140d74f40, 0x140d7ce8c, 0x140d7ced0,
    0x140d7cf58, 0x140d7d0a0, 0x140d7fbdc, 0x140d7fc48, 0x140d801ac, 0x140dab7a0, 0x140a78940, 0x140d6d4f8,
];
/// The same functions in the Butch Jobs beta 1.2.21765, in the same order (equal but for the addresses inside).
const KNOWN_BETA: [u64; 32] = [
    0x1407b8be0, 0x1409d5fe0, 0x1409d6010, 0x1409d6130, 0x1409d7370, 0x140a28d10, 0x140a99660, 0x140aa3ac0,
    0x140c26980, 0x140c26d60, 0x140c270a0, 0x140c696e0, 0x140c6c6f0, 0x140c6c870, 0x140d1b740, 0x140d6ac30,
    0x140d8a4a0, 0x140da03c0, 0x140da045c, 0x140da047c, 0x140da0ca0, 0x140da1250, 0x140da919c, 0x140da91e0,
    0x140da9268, 0x140da93b0, 0x140dabeec, 0x140dabf58, 0x140dac4bc, 0x140dd7ab0, 0x140a997c0, 0x140d99808,
];

/// One record of the `MEW_GOLD` file: function, round and what it left.
const GOLD_LEN: usize = 16 + core::mem::size_of::<Left>();

static mut DATA: (usize, usize) = (0, 0);

unsafe fn finish() -> ! {
    let mut h = 0xcbf2_9ce4_8422_2325u64;
    // the stack only from the arguments up: below there is nothing that counts
    for (at, len) in [DATA, (ARGS, ARGS_LEN), (RSP + 8, 0x1000)] {
        for w in core::slice::from_raw_parts(at as *const u64, len / 8) {
            h = (h ^ w).wrapping_mul(0x9E37_79B9_7F4A_7C15).rotate_left(29);
        }
    }
    let o = &mut *(OUT as *mut Left);
    o.mem = h;
    o.ok = 1;
    libc::_exit(0)
}
#[cfg(target_arch = "x86_64")]
extern "C" fn native_done() -> ! {
    unsafe { finish() }
}

extern "C" fn no_host(c: *mut SeCpu, _: u64) -> i32 {
    unsafe { (*c).error = SE_TARGET };
    SE_TARGET
}

unsafe fn translated(f: u64) -> ! {
    let mut c: Box<SeCpu> = Box::new(core::mem::zeroed());
    let regs = CTX as *const u64;
    for i in 0..16 {
        c.r[i] = *regs.add(i);
        c.xmm[i] = *((CTX + 0x100 + i * 16) as *const [u8; 16]);
    }
    *(c.r[4] as *mut u64) = BACK;
    c.mxcsr = 0x1f80;
    c.flags = 2;
    c.call_limit = 16384;
    c.dispatch = Some(no_host);
    c.call_table = crate::w64_jit_call_table();
    let rc = crate::w64_jit_call(&mut *c, f);
    if rc != SE_OK || c.rip != BACK {
        libc::_exit(7);
    }
    let o = &mut *(OUT as *mut Left);
    o.r = c.r;
    o.x = c.xmm;
    finish()
}

extern "C" fn crashed(_: i32) {
    unsafe { libc::_exit(9) }
}

/// Run `f` in a child; `None` if it did not get to the end.
unsafe fn run(f: u64, native: bool) -> Option<Left> {
    let o = OUT as *mut Left;
    core::ptr::write_bytes(o as *mut u8, 0, core::mem::size_of::<Left>());
    let pid = libc::fork();
    if pid == 0 {
        // a handler that leaves, on its own stack: the default action would write a core dump for each crash
        let alt = libc::stack_t { ss_sp: (CTX + 0x1000) as *mut _, ss_flags: 0, ss_size: 0x8000 };
        libc::sigaltstack(&alt, core::ptr::null_mut());
        for sig in [libc::SIGSEGV, libc::SIGBUS, libc::SIGILL, libc::SIGFPE, libc::SIGTRAP, libc::SIGSYS, libc::SIGABRT] {
            let mut sa: libc::sigaction = core::mem::zeroed();
            sa.sa_sigaction = crashed as *const () as usize;
            sa.sa_flags = libc::SA_ONSTACK;
            libc::sigaction(sig, &sa, core::ptr::null_mut());
        }
        let t = libc::itimerval { it_interval: core::mem::zeroed(), it_value: libc::timeval { tv_sec: if native { 0 } else { 5 }, tv_usec: 20_000 } };
        libc::setitimer(1 /* ITIMER_VIRTUAL */, &t, core::ptr::null_mut());
        if native { mew_test_native(f) } else { translated(f) }
    }
    let mut st = 0;
    libc::waitpid(pid, &mut st, 0);
    ((*o).ok == 1).then_some(*o)
}

/// A copy of MXCSR: the JIT does not keep its sticky exception flags (the low six bits), and the game never looks.
fn mxcsr(a: u64, b: u64) -> bool {
    a & !0x3f == 0x1f80 && b & !0x3f == 0x1f80
}

/// Same bits, or both a NaN (which one an operation gives depends on the processor).
fn same_xmm(a: &[u8; 16], b: &[u8; 16]) -> bool {
    let f = |v: &[u8; 16], k: usize| f32::from_le_bytes(v[k * 4..k * 4 + 4].try_into().unwrap());
    let g = |v: &[u8; 16], k: usize| f64::from_le_bytes(v[k * 8..k * 8 + 8].try_into().unwrap());
    a == b
        || (0..4).all(|k| f(a, k).to_bits() == f(b, k).to_bits() || (f(a, k).is_nan() && f(b, k).is_nan()))
        || (0..2).all(|k| g(a, k).to_bits() == g(b, k).to_bits() || (g(a, k).is_nan() && g(b, k).is_nan()))
}

unsafe fn map(at: usize, len: usize, shared: bool) {
    let p = libc::mmap(at as *mut _, len, libc::PROT_READ | libc::PROT_WRITE | if at as u64 == BASE || at == CTX { libc::PROT_EXEC } else { 0 },
        libc::MAP_ANONYMOUS | MAP_FIXED_NOREPLACE | if shared { libc::MAP_SHARED } else { libc::MAP_PRIVATE }, -1, 0);
    assert_eq!(p as usize, at);
}

/// Arguments for one run: pointers into the buffer, small numbers and floats, in registers and in memory.
unsafe fn fill(rng: &mut Rng) {
    let word = |rng: &mut Rng| match rng.next() % 8 {
        0..=2 => (ARGS as u64) + (rng.next() % (ARGS_LEN as u64 / 2)) / 16 * 16,
        3 | 4 => rng.next() % 32,
        5 => (((rng.next() % 4000) as f32 - 2000.0) / 16.0).to_bits() as u64 * 0x1_0000_0001,
        _ => 0,
    };
    for w in core::slice::from_raw_parts_mut(ARGS as *mut u64, ARGS_LEN / 8) {
        *w = word(rng);
    }
    for w in core::slice::from_raw_parts_mut((RSP + 8) as *mut u64, 0x1000 / 8) {
        *w = word(rng);
    }
    let r = CTX as *mut u64;
    for i in 0..16 {
        *r.add(i) = word(rng);
    }
    for i in [1, 2] {
        *r.add(i) = (ARGS as u64) + (rng.next() % 0x4000) / 16 * 16;
    }
    *r.add(4) = RSP as u64;
    for i in 0..32 {
        *((CTX + 0x100) as *mut u64).add(i) = ((((rng.next() % 4000) as f64 - 2000.0) / 16.0) as f32).to_bits() as u64;
    }
}

#[test]
fn whole_functions() {
    let Ok(path) = std::env::var("MEW_EXE") else { return };
    let threads: usize = std::env::var("MEW_THREADS").ok().and_then(|v| v.parse().ok()).unwrap_or(8);
    let (base, img) = crate::pretranslate::map_file(&std::fs::read(path).unwrap()).unwrap();
    assert_eq!(base, BASE);
    unsafe {
        map(BASE as usize, (img.len() + 0xfff) & !0xfff, false);
        core::ptr::copy_nonoverlapping(img.as_ptr(), BASE as *mut u8, img.len());
        let pe = MappedPe::from_memory(BASE, BASE as *const u8, img.len());
        DATA = ((pe.code_hi as usize + 0xfff) & !0xfff, (img.len() - (pe.code_hi - BASE) as usize - 0x1000) & !7);

        // MEW_CACHE=dir: the cache is already there
        let ready = std::env::var("MEW_CACHE").ok();
        let dir = ready.as_ref().map_or(std::env::temp_dir().join("mewjit-functest"), |d| d.into());
        let t0 = std::time::Instant::now();
        if ready.is_none() {
            let _ = std::fs::remove_dir_all(&dir);
            crate::pretranslate::run(&pe, &crate::code_sha16(&pe), &dir, threads, crate::lower::host_isa(), &|_, _| true).unwrap();
        }
        let cdir = CString::new(dir.to_str().unwrap()).unwrap();
        assert_eq!(crate::w64_jit_init(BASE, BASE as *const u8, img.len(), cdir.as_ptr()), 0);
        let (mut comp, mut cached) = (0, 0);
        crate::w64_jit_stats(&mut comp, &mut cached);
        assert!(cached > 40000, "only {cached} functions came from the cache");
        eprintln!("translated and loaded in {:.0} s", t0.elapsed().as_secs_f32());

        let vas: Vec<u64> = pe.pdata.iter().map(|p| p.0).filter(|&v| pe.root_of(v) == Some(v)).collect();
        // MEW_STEP=n: only one of every n functions
        let step: usize = std::env::var("MEW_STEP").ok().and_then(|v| v.parse().ok()).unwrap_or(1);
        let vas: Vec<u64> = vas.into_iter().step_by(step).collect();
        // MEW_ONLY=140a787e0,...: only these
        let only: Option<Vec<u64>> = std::env::var("MEW_ONLY").ok().map(|v| v.split(',').map(|x| u64::from_str_radix(x, 16).unwrap()).collect());
        let vas: Vec<u64> = vas.into_iter().filter(|v| only.as_ref().is_none_or(|o| o.contains(v))).collect();
        let gold_path = std::env::var("MEW_GOLD").ok();
        let mut gold = std::collections::HashMap::new();
        if cfg!(target_arch = "x86_64") {
            if let Some(p) = &gold_path { let _ = std::fs::remove_file(p); }
        } else {
            for r in std::fs::read(gold_path.as_ref().expect("MEW_GOLD")).unwrap().chunks_exact(GOLD_LEN) {
                let w = |o: usize| u64::from_le_bytes(r[o..o + 8].try_into().unwrap());
                gold.insert((w(0), w(8)), core::ptr::read_unaligned(r[16..].as_ptr() as *const Left));
            }
        }
        let rounds: u64 = std::env::var("MEW_ROUNDS").ok().and_then(|v| v.parse().ok()).unwrap_or(1);
        // tried, compared, different: shared with the workers, which are processes because each one forks its own children
        let count = libc::mmap(core::ptr::null_mut(), 4096, libc::PROT_READ | libc::PROT_WRITE, libc::MAP_SHARED | libc::MAP_ANONYMOUS, -1, 0) as *const std::sync::atomic::AtomicU64;
        let count = core::slice::from_raw_parts(count, 4);
        let add = |i: usize| count[i].fetch_add(1, std::sync::atomic::Ordering::Relaxed);
        let mut pids = Vec::new();
        for w in 0..threads {
            let pid = libc::fork();
            if pid != 0 {
                pids.push(pid);
                continue;
            }
            map(CTX, 0x9000, true);
            core::ptr::copy_nonoverlapping([0xffu8, 0x24, 0x25, 0x08, 0x07, 0, 0x31].as_ptr(), BACK as *mut u8, 7);
            map(ARGS, ARGS_LEN, false);
            map(STACK, STACK_LEN, false);
            for (k, &va) in vas.iter().enumerate().skip(w).step_by(threads) {
                for round in 0..rounds {
                    let mut rng = Rng(0x9e37_79b9_7f4a_7c15 ^ (k as u64 * 0x1234_5679 + round * 77 + 1));
                    rng.next();
                    fill(&mut rng);
                    add(0);
                    let key = (va, round);
                    let a = if cfg!(target_arch = "x86_64") { run(va, true) } else { gold.get(&key).copied() };
                    let Some(a) = a else { continue };
                    if let (Some(p), true) = (&gold_path, cfg!(target_arch = "x86_64")) {
                        use std::io::Write;
                        let mut f = std::fs::OpenOptions::new().create(true).append(true).open(p).unwrap();
                        let b = core::slice::from_raw_parts(&a as *const Left as *const u8, GOLD_LEN - 16);
                        f.write_all(&[&va.to_le_bytes()[..], &round.to_le_bytes()[..], b].concat()).unwrap();
                    }
                    add(1);
                    let what = match run(va, false) {
                        None => "the JIT did not finish".to_string(),
                        Some(b) => {
                            let mut s = String::new();
                            for i in 0..16 {
                                if a.r[i] != b.r[i] && !mxcsr(a.r[i], b.r[i]) { s += &format!(" r{i} {:x}/{:x}", a.r[i], b.r[i]); }
                                if !same_xmm(&a.x[i], &b.x[i]) { s += &format!(" xmm{i} {:02x?}/{:02x?}", a.x[i], b.x[i]); }
                            }
                            if a.mem != b.mem { s += " memory"; }
                            s
                        }
                    };
                    if !what.is_empty() {
                        let known = if img.len() == 22749184 { &KNOWN_BETA } else { &KNOWN };
                        let new = !known.contains(&va);
                        if new {
                            add(3);
                        }
                        if add(2) < 400 {
                            eprintln!("{va:x} round {round}{}: processor/JIT{what}", if new { " NEW" } else { "" });
                        }
                    }
                }
            }
            libc::_exit(0);
        }
        for p in pids {
            libc::waitpid(p, core::ptr::null_mut(), 0);
        }
        let n = |i: usize| count[i].load(std::sync::atomic::Ordering::Relaxed);
        eprintln!("{} runs, {} completed by the processor, {} different, {} of them not known, {:.0} s", n(0), n(1), n(2), n(3), t0.elapsed().as_secs_f32());
        if ready.is_none() {
            let _ = std::fs::remove_dir_all(dir);
        }
        assert!(n(1) * 10 > n(0), "too few functions to mean anything");
        assert_eq!(n(3), 0);
    }
}
