//! Clean-room `libmewjit.a` entrypoint: on-device x86-64 -> ARM64/x86-64 Cranelift JIT
//! for Win64 PE images (zero copyrighted game bytes).

pub mod arena;
pub mod cache;
mod link;
mod pretranslate;
pub mod cpu;
pub mod decoder;
pub mod lower;
pub mod lower_ext;
pub mod memory;
pub mod sha256;
mod vector;

#[cfg(all(test, target_arch = "x86_64"))]
mod difftest;
#[cfg(test)]
mod functest;
#[cfg(test)]
mod linktest;
#[cfg(test)]
mod snippets;

use crate::arena::{CodeTable, WxArena};
use crate::cache::{DiskCache, FLAG_EH};
use crate::cpu::*;
use crate::decoder::MappedPe;
use core::ffi::{c_char, c_void, CStr};
use std::sync::atomic::{AtomicPtr, AtomicU64, AtomicUsize, Ordering};
use std::sync::{Mutex, OnceLock, RwLock};

static LOG_HOOK: AtomicPtr<c_void> = AtomicPtr::new(core::ptr::null_mut());

pub(crate) fn jit_log(msg: &str) {
    let h = LOG_HOOK.load(Ordering::Acquire);
    if !h.is_null() {
        if let Ok(cs) = std::ffi::CString::new(msg) {
            let log_fn: extern "C" fn(*const c_char) = unsafe { core::mem::transmute(h) };
            log_fn(cs.as_ptr());
            return;
        }
    }
    eprintln!("{msg}");
}

struct JitEngine {
    images: RwLock<Vec<MappedPe>>,
    skip_vas: RwLock<Vec<u64>>,
    no_direct: RwLock<Vec<u64>>,
    nt_table: CodeTable,
    arena: WxArena,
    compile_lock: Mutex<()>,
    cache: RwLock<Option<DiskCache>>,
    compiled_count: AtomicU64,
    cache_loaded_count: AtomicU64,
}

impl JitEngine {
    fn new() -> Self {
        Self {
            images: RwLock::new(Vec::new()),
            skip_vas: RwLock::new(Vec::new()),
            no_direct: RwLock::new(Vec::new()),
            nt_table: CodeTable::new(),
            arena: WxArena::new(),
            compile_lock: Mutex::new(()),
            cache: RwLock::new(None),
            compiled_count: AtomicU64::new(0),
            cache_loaded_count: AtomicU64::new(0),
        }
    }

    #[inline(always)]
    pub(crate) fn nt_fast_lookup(&self, target: u64) -> Option<(SeNtFn64, bool)> {
        if let Some(hit) = self.nt_table.get_tagged(target) {
            return Some(hit);
        }
        self.find_or_compile(target)
    }

    fn find_or_compile(&self, target: u64) -> Option<(SeNtFn64, bool)> {
        if let Some(hit) = self.nt_table.get_tagged(target) {
            return Some(hit);
        }
        if let Ok(skips) = self.skip_vas.read() {
            if skips.contains(&target) {
                return None;
            }
        }

        let _guard = self.compile_lock.lock().unwrap();
        if let Some(hit) = self.nt_table.get_tagged(target) {
            return Some(hit);
        }

        let imgs = self.images.read().unwrap();
        let pe = imgs.iter().find(|p| p.contains_code(target))?;
        let has_eh = pe.is_eh_entry(target);

        let decoded = match decoder::decode_function(pe, target, 0) {
            Ok(d) => d,
            Err(e) => {
                jit_log(&format!("[jit] decode_err target=0x{target:x} err={e}"));
                return None;
            }
        };

        let compiled = match lower::compile_function(&decoded, 0, true) {
            Ok(c) => c,
            Err(e) => {
                jit_log(&format!("[jit] compile_err target=0x{target:x} err={e}"));
                return None;
            }
        };

        // Persist unpatched template bytes + relocs to on-device cache before patching.
        if let Ok(cache_guard) = self.cache.read() {
            if let Some(ref dc) = *cache_guard {
                let flags = if has_eh { FLAG_EH } else { 0 };
                dc.append(target, flags, &compiled);
            }
        }

        let mut patched = compiled.bytes;
        if let Err(e) = lower::patch_relocs(&mut patched, &compiled.relocs) {
            jit_log(&format!("[jit] reloc_err target=0x{target:x} err={e}"));
            return None;
        }

        // Concurrent-safe W^X emit: never toggles PROT_EXEC off any page with live code.
        let ptr = match self.arena.emit_live(&patched) {
            Ok(p) => p,
            Err(e) => {
                jit_log(&format!("[jit] arena_err target=0x{target:x} err={e}"));
                return None;
            }
        };

        let func: SeNtFn64 = unsafe { core::mem::transmute(ptr) };
        self.nt_table.insert_tagged(target, func, has_eh);
        call_table_set(target, func, has_eh);
        let n = self.compiled_count.fetch_add(1, Ordering::Relaxed) + 1;
        if n <= 8 || (n & (n - 1)) == 0 {
            jit_log(&format!(
                "[jit] compiled count={n} target=0x{target:x} insns={} bytes={} eh={}",
                decoded.instructions.len(),
                patched.len(),
                has_eh as u8
            ));
        }
        Some((func, has_eh))
    }
}

/// Direct-call table: one host function pointer per 16 bytes of guest code (MSVC aligns functions to 16), so a guest
/// call is a load and an indirect branch. Entries without code point to `se_jit_miss_stub`.
struct CallTable {
    lo: u64,
    slots: Box<[AtomicUsize]>,
}
static CALL_TABLE: OnceLock<CallTable> = OnceLock::new();

fn call_table_init(lo: u64, hi: u64) {
    CALL_TABLE.get_or_init(|| {
        let miss = memory::se_jit_miss_stub as *const () as usize;
        let n = ((hi - lo) as usize).div_ceil(16);
        CallTable { lo, slots: (0..n).map(|_| AtomicUsize::new(miss)).collect() }
    });
}

pub(crate) fn call_table_set(target: u64, func: SeNtFn64, has_eh: bool) {
    let Some(t) = CALL_TABLE.get() else { return };
    if target < t.lo || (target - t.lo) % 16 != 0 {
        return;
    }
    if let Some(s) = t.slots.get(((target - t.lo) / 16) as usize) {
        let p = if has_eh { memory::se_jit_eh_stub as *const () as usize } else { func as *const () as usize };
        s.store(p, Ordering::Release);
    }
}

/// Run the host function `f` instead of the guest function at `va`, called like translated code (it reads its arguments
/// from the register file, pops the return address and sets `rip`). Returns the translated function, for the cases `f`
/// leaves to it, or null if it could not be translated or was not announced with `w64_jit_no_direct`. Call it after
/// `w64_jit_init`, before the game starts.
#[no_mangle]
pub unsafe extern "C" fn w64_jit_native(va: u64, f: SeNtFn64) -> *const c_void {
    let eng = engine();
    if !eng.no_direct.read().is_ok_and(|v| v.contains(&va)) {
        jit_log(&format!("[jit] 0x{va:x} was not announced: not replaced"));
        return core::ptr::null();
    }
    let Some((orig, _)) = eng.nt_fast_lookup(va) else { return core::ptr::null() };
    eng.nt_table.insert_tagged(va, f, false);
    call_table_set(va, f, false);
    orig as *const c_void
}

/// The host will replace the function at `va` (`w64_jit_native`): translated code must not call it directly. Call it
/// before `w64_jit_init`, which decides where every call goes.
#[no_mangle]
pub unsafe extern "C" fn w64_jit_no_direct(va: u64) {
    if let Ok(mut v) = engine().no_direct.write() {
        if !v.contains(&va) {
            v.push(va);
        }
    }
}

/// For the profiler: the guest function whose translated code holds the host address `pc`, or 0. Sorts the whole table
/// again when functions have been added, so not for hot paths.
#[no_mangle]
pub extern "C" fn w64_jit_va_of_pc(pc: u64) -> u64 {
    static MAP: Mutex<(u64, Vec<(usize, u64)>)> = Mutex::new((0, Vec::new()));
    let eng = engine();
    let blocks = eng.arena.blocks();
    let Some(&(lo, hi)) = blocks.iter().find(|b| (b.0..b.1).contains(&(pc as usize))) else { return 0 };
    let Ok(mut m) = MAP.lock() else { return 0 };
    let n = eng.compiled_count.load(Ordering::Relaxed) + eng.cache_loaded_count.load(Ordering::Relaxed);
    if m.0 != n || m.1.is_empty() {
        m.1 = eng.nt_table.entries();
        m.1.sort_unstable();
        m.0 = n;
    }
    let i = m.1.partition_point(|e| e.0 <= pc as usize);
    if i == 0 || m.1[i - 1].0 < lo || m.1[i - 1].0 >= hi { 0 } else { m.1[i - 1].1 }
}

/// For `SeCpu.call_table` (the runtime sets it in every register file).
#[no_mangle]
pub extern "C" fn w64_jit_call_table() -> *const c_void {
    CALL_TABLE.get().map_or(core::ptr::null(), |t| t.slots.as_ptr() as *const c_void)
}

static HOOK_VAS: RwLock<Vec<u64>> = RwLock::new(Vec::new());

pub(crate) fn is_hooked(va: u64) -> bool {
    HOOK_VAS.read().map(|h| h.contains(&va)).unwrap_or(false)
}

static ENGINE: OnceLock<JitEngine> = OnceLock::new();

fn engine() -> &'static JitEngine {
    ENGINE.get_or_init(JitEngine::new)
}

#[inline(always)]
pub(crate) fn nt_fast_lookup_global(entry: u64) -> Option<(SeNtFn64, bool)> {
    engine().nt_fast_lookup(entry)
}

// ============================================================================
// Clean-room C ABI (`runtime/src/w64_jit.h`)
// ============================================================================

#[no_mangle]
pub unsafe extern "C" fn w64_jit_set_eh_hook(eh_call_fn: *mut c_void) {
    memory::EH_CALL_HOOK.store(eh_call_fn, Ordering::Release);
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_set_log_hook(log_fn: *mut c_void) {
    LOG_HOOK.store(log_fn, Ordering::Release);
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_set_entry_hook(entry_hook_fn: *mut c_void) {
    memory::ENTRY_HOOK.store(entry_hook_fn, Ordering::Release);
}

// The launcher can prepare more than one executable in the same process.
#[no_mangle]
pub extern "C" fn w64_jit_clear_hooks() {
    if let Ok(mut h) = HOOK_VAS.write() {
        h.clear();
    }
}

/// Call the entry hook whenever the guest function at `va` starts. Call it before `w64_jit_init`.
#[no_mangle]
pub unsafe extern "C" fn w64_jit_hook_va(va: u64) {
    if let Ok(mut h) = HOOK_VAS.write() {
        if !h.contains(&va) {
            h.push(va);
        }
    }
}

/// Returns 1 if `target` lies within the same `.pdata` RUNTIME_FUNCTION range as `func_va`.
#[no_mangle]
pub extern "C" fn w64_jit_in_same_func(func_va: u64, target: u64) -> i32 {
    let eng = engine();
    let imgs = eng.images.read().unwrap();
    for pe in imgs.iter() {
        if let Some(root) = pe.root_of(func_va) {
            return i32::from(pe.root_of(target) == Some(root));
        }
    }
    0
}

/// Execute a single compiled chunk at `target` without pushing a new EH frame.
#[no_mangle]
pub unsafe extern "C" fn w64_jit_step_raw(c: *mut SeCpu, target: u64) -> i32 {
    if c.is_null() {
        return SE_TARGET;
    }
    let eng = engine();
    let Some((func, _)) = eng.nt_fast_lookup(target) else {
        (*c).rip = target;
        (*c).error = SE_TARGET;
        return SE_TARGET;
    };
    func(c)
}

/// Exclude a guest VA from JIT compilation so calls route to the host runtime override table.
#[no_mangle]
pub unsafe extern "C" fn w64_jit_skip_va(va: u64) {
    let eng = engine();
    let mut skips = eng.skip_vas.write().unwrap();
    if !skips.contains(&va) {
        skips.push(va);
    }
}

/// Name of a game build in the cache: the hash of its code, the part that loading does not modify.
fn code_sha16(pe: &MappedPe) -> String {
    let code = pe.slice_from(pe.code_lo, (pe.code_hi - pe.code_lo) as usize).unwrap_or(&[]);
    sha256::sha256_hex_prefix(code, 8)
}

/// Translate the whole program in `exe` into `cache_dir` with `threads` threads. `progress(ctx, done, total)` returns 0 to
/// stop. Returns the number of functions, or a negative number: -1 stopped or not written, -2 not a 64-bit program.
#[no_mangle]
pub unsafe extern "C" fn w64_jit_pretranslate(
    exe: *const u8,
    exe_len: usize,
    cache_dir: *const c_char,
    threads: i32,
    progress: extern "C" fn(*mut c_void, i32, i32) -> i32,
    ctx: *mut c_void,
) -> i32 {
    let Some((base, img)) = pretranslate::map_file(core::slice::from_raw_parts(exe, exe_len)) else { return -2 };
    let pe = MappedPe::from_memory(base, img.as_ptr(), img.len());
    let dir = std::path::PathBuf::from(CStr::from_ptr(cache_dir).to_str().unwrap_or(""));
    let ctx = ctx as usize;
    let lock = Mutex::new(());
    let cb = |done: usize, total: usize| -> bool {
        let _g = lock.lock().unwrap();
        progress(ctx as *mut c_void, done as i32, total as i32) != 0
    };
    let run = || pretranslate::run(&pe, &code_sha16(&pe), &dir, threads as usize, lower::host_isa(), &cb);
    match std::panic::catch_unwind(std::panic::AssertUnwindSafe(run)).unwrap_or(None) {
        Some(o) => {
            jit_log(&format!("[jit] translated {} functions, {} MB, {} left for later", o.functions, o.code_bytes >> 20, o.failed));
            o.functions as i32
        }
        None => -1,
    }
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_init(
    image_base: u64,
    image_bytes: *const u8,
    image_size: usize,
    cache_dir: *const c_char,
) -> i32 {
    if image_bytes.is_null() || image_size == 0 {
        return -1;
    }
    let eng = engine();
    let pe = MappedPe::from_memory(image_base, image_bytes, image_size);
    let pe_sha16 = code_sha16(&pe);

    eng.nt_table.clear();
    call_table_init(pe.code_lo, pe.code_hi);
    let cache_dir_str = if !cache_dir.is_null() {
        CStr::from_ptr(cache_dir).to_str().unwrap_or("")
    } else {
        ""
    };
    let skips = eng.skip_vas.read().unwrap();
    let (dc, loaded) = DiskCache::open_and_load(
        cache_dir_str,
        &pe_sha16,
        image_size as u64,
        &eng.arena,
        &eng.nt_table,
        &skips,
        &eng.no_direct.read().unwrap(),
        (pe.code_lo, pe.code_hi),
    );
    drop(skips);
    eng.cache_loaded_count.store(loaded as u64, Ordering::Relaxed);
    *eng.cache.write().unwrap() = dc;

    jit_log(&format!(
        "[jit] init base=0x{:x} size=0x{:x} code=0x{:x}..0x{:x} pdata={} eh={} cached={} sha16={}",
        pe.base,
        pe.size,
        pe.code_lo,
        pe.code_hi,
        pe.pdata.len(),
        pe.eh_funcs.len(),
        loaded,
        pe_sha16
    ));
    let (direct, stubs) = link::counts();
    jit_log(&format!("[jit] {direct} direct calls, {stubs} functions called through the table"));
    let mut imgs = eng.images.write().unwrap();
    imgs.clear();
    imgs.push(pe);
    0
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_add_image(
    image_base: u64,
    image_bytes: *const u8,
    image_size: usize,
) -> i32 {
    if image_bytes.is_null() || image_size == 0 {
        return -1;
    }
    let eng = engine();
    let pe = MappedPe::from_memory(image_base, image_bytes, image_size);
    eprintln!(
        "[jit] add_image base=0x{:x} size=0x{:x} code=0x{:x}..0x{:x} pdata={} eh={}",
        pe.base,
        pe.size,
        pe.code_lo,
        pe.code_hi,
        pe.pdata.len(),
        pe.eh_funcs.len()
    );
    eng.images.write().unwrap().push(pe);
    0
}

#[no_mangle]
pub unsafe extern "C" fn w64_jit_call(c: *mut SeCpu, mut target: u64) -> i32 {
    if c.is_null() {
        return SE_TARGET;
    }
    let eng = engine();
    loop {
        let Some((func, has_eh)) = eng.nt_fast_lookup(target) else {
            if let Some(disp) = (*c).dispatch {
                return disp(c, target);
            }
            (*c).rip = target;
            (*c).error = SE_TARGET;
            return SE_TARGET;
        };
        let rc = memory::invoke_jit(c, target, func, has_eh);
        if rc == SE_TAIL_PENDING && (*c).error == SE_OK {
            target = (*c).rip;
            continue;
        }
        return rc;
    }
}

/// Direct continuation entry (skips EH push since caller's landing pad is already active).
#[no_mangle]
pub unsafe extern "C" fn w64_jit_call_raw(c: *mut SeCpu, mut target: u64) -> i32 {
    if c.is_null() {
        return SE_TARGET;
    }
    let eng = engine();
    let Some((func, _)) = eng.nt_fast_lookup(target) else {
        (*c).rip = target;
        (*c).error = SE_TARGET;
        return SE_TARGET;
    };
    let mut rc = func(c);
    while rc == SE_TAIL_PENDING && (*c).error == SE_OK {
        target = (*c).rip;
        let Some((f2, eh2)) = eng.nt_fast_lookup(target) else {
            if let Some(disp) = (*c).dispatch {
                return disp(c, target);
            }
            (*c).rip = target;
            (*c).error = SE_TARGET;
            return SE_TARGET;
        };
        rc = memory::invoke_jit(c, target, f2, eh2);
    }
    rc
}

#[no_mangle]
pub extern "C" fn w64_jit_stats(compiled_out: *mut u64, cached_out: *mut u64) {
    let eng = engine();
    if !compiled_out.is_null() {
        unsafe { *compiled_out = eng.compiled_count.load(Ordering::Relaxed); }
    }
    if !cached_out.is_null() {
        unsafe { *cached_out = eng.cache_loaded_count.load(Ordering::Relaxed); }
    }
}
