//! Translated code on disk (`<userdir>/jit_cache/mewjit-v<N>-<arch>-<sha16>.bin`), for one game build.
//!
//! Format: a 32-byte header (magic, version, helper count, image size, flags) and records, one per function, with the
//! machine code, its `(offset, helper id)` slots still empty and its `(offset, function)` direct calls. `patch_relocs`
//! fills the slots with the addresses of the running process and `link.rs` the calls, so the file survives ASLR. A
//! record cut short at the end is ignored.
//! `pretranslate.rs` writes a complete file in one go; what is found later, while playing, is appended.

use crate::arena::{CodeTable, WxArena};
use crate::cpu::SeNtFn64;
use crate::link::Plan;
use crate::lower::{patch_relocs, CompiledCode};
use crate::memory::HELPER_COUNT;
use std::collections::HashMap;
use std::fs::{self, File, OpenOptions};
use std::io::{Seek, SeekFrom, Write};
use std::os::fd::AsRawFd;
use std::path::{Path, PathBuf};
use std::sync::Mutex;

const CACHE_MAGIC: &[u8; 8] = b"MEWJIT01";
// android/app/build.gradle.kts reads this line: the app translates the game again when it changes.
// Our own numbers, above 100: the layout is that of MewDroid Duo's format 6, but the code has other entry hooks (only the
// null guards of runtime/src/w64_jit.c), so a file must never be shared with it. Raise it when the hooks change.
pub const CACHE_VERSION: u32 = 108;
const HEADER_LEN: usize = 32;
const RECORD_LEN: usize = 28;
const RECORD_MAGIC: u32 = 0x5245_4331; // "REC1"
pub const FLAG_EH: u32 = 4;
const FLAG_COMPLETE: u32 = 1;

pub struct DiskCache {
    writer: Mutex<Option<File>>,
}

pub fn cache_path(dir: &Path, pe_sha16: &str) -> PathBuf {
    let arch = if cfg!(target_arch = "aarch64") { "aarch64" } else { "x86_64" };
    dir.join(format!("mewjit-v{CACHE_VERSION}-{arch}-{pe_sha16}.bin"))
}

fn header(pe_size: u64, flags: u32) -> [u8; HEADER_LEN] {
    let mut h = [0u8; HEADER_LEN];
    h[0..8].copy_from_slice(CACHE_MAGIC);
    h[8..12].copy_from_slice(&CACHE_VERSION.to_le_bytes());
    h[12..16].copy_from_slice(&(HELPER_COUNT as u32).to_le_bytes());
    h[16..24].copy_from_slice(&pe_size.to_le_bytes());
    h[24..28].copy_from_slice(&flags.to_le_bytes());
    h
}

fn push_record(buf: &mut Vec<u8>, va: u64, flags: u32, code: &CompiledCode) {
    buf.extend_from_slice(&RECORD_MAGIC.to_le_bytes());
    buf.extend_from_slice(&va.to_le_bytes());
    buf.extend_from_slice(&flags.to_le_bytes());
    buf.extend_from_slice(&(code.bytes.len() as u32).to_le_bytes());
    buf.extend_from_slice(&(code.relocs.len() as u32).to_le_bytes());
    buf.extend_from_slice(&(code.calls.len() as u32).to_le_bytes());
    for &(off, id) in &code.relocs {
        buf.extend_from_slice(&off.to_le_bytes());
        buf.extend_from_slice(&(id as u32).to_le_bytes());
    }
    for &(off, va) in &code.calls {
        buf.extend_from_slice(&off.to_le_bytes());
        buf.extend_from_slice(&va.to_le_bytes());
    }
    buf.extend_from_slice(&code.bytes);
}

struct Record {
    va: u64,
    flags: u32,
    relocs: Vec<(u32, u16)>,
    calls: Vec<(u32, u64)>,
    code: core::ops::Range<usize>,
}

/// Every whole record of the file, and where the last one ends.
fn parse(d: &[u8]) -> (Vec<Record>, usize) {
    let u32at = |o: usize| u32::from_le_bytes(d[o..o + 4].try_into().unwrap());
    let mut out = Vec::new();
    let mut o = HEADER_LEN;
    while o + RECORD_LEN <= d.len() && u32at(o) == RECORD_MAGIC {
        let va = u64::from_le_bytes(d[o + 4..o + 12].try_into().unwrap());
        let (flags, len, n) = (u32at(o + 12), u32at(o + 16) as usize, u32at(o + 20) as usize);
        let nc = u32at(o + 24) as usize;
        let calls = o + RECORD_LEN + n * 8;
        let code = calls + nc * 12;
        if len == 0 || len > 16 << 20 || n > 1 << 20 || nc > 1 << 20 || code + len > d.len() {
            break;
        }
        let relocs: Vec<(u32, u16)> = (0..n).map(|i| (u32at(o + RECORD_LEN + i * 8), u32at(o + RECORD_LEN + 4 + i * 8) as u16)).collect();
        if relocs.iter().any(|r| r.0 as usize + 8 > len || r.1 as usize >= HELPER_COUNT) {
            break;
        }
        let calls: Vec<(u32, u64)> = (0..nc)
            .map(|i| calls + i * 12)
            .map(|o| (u32at(o), u64::from_le_bytes(d[o + 4..o + 12].try_into().unwrap())))
            .collect();
        if calls.iter().any(|c| c.0 as usize + 4 > len) {
            break;
        }
        out.push(Record { va, flags, relocs, calls, code: code..code + len });
        o = code + len;
    }
    (out, o)
}

impl DiskCache {
    pub fn open_and_load(
        cache_dir: &str,
        pe_sha16: &str,
        pe_size: u64,
        arena: &WxArena,
        nt_table: &CodeTable,
        skip_vas: &[u64],
        no_direct: &[u64],
        code: (u64, u64),
    ) -> (Option<Self>, usize) {
        if cache_dir.is_empty() {
            return (None, 0);
        }
        let dir = PathBuf::from(cache_dir);
        if fs::create_dir_all(&dir).is_err() {
            return (None, 0);
        }
        let path = cache_path(&dir, pe_sha16);
        let mut loaded = 0;
        let mut valid = 0usize;
        if let Ok(f) = File::open(&path) {
            let len = f.metadata().map(|m| m.len() as usize).unwrap_or(0);
            if len >= HEADER_LEN {
                let p = unsafe { libc::mmap(core::ptr::null_mut(), len, libc::PROT_READ, libc::MAP_PRIVATE, f.as_raw_fd(), 0) };
                if p != libc::MAP_FAILED {
                    let d = unsafe { core::slice::from_raw_parts(p as *const u8, len) };
                    if d[..24] == header(pe_size, 0)[..24] {
                        let (recs, end) = parse(d);
                        valid = end;
                        loaded = Self::install(d, &recs, arena, nt_table, skip_vas, no_direct, code);
                    }
                    unsafe { libc::munmap(p, len) };
                }
            }
        }
        let writer = if valid > 0 {
            OpenOptions::new().write(true).open(&path).ok().and_then(|mut f| {
                f.set_len(valid as u64).ok()?;
                f.seek(SeekFrom::End(0)).ok()?;
                Some(f)
            })
        } else {
            File::create(&path).ok().and_then(|mut f| f.write_all(&header(pe_size, 0)).ok().map(|_| f))
        };
        (Some(Self { writer: Mutex::new(writer) }), loaded)
    }

    /// Copy all the code into one executable block and publish it.
    fn install(
        d: &[u8],
        recs: &[Record],
        arena: &WxArena,
        nt_table: &CodeTable,
        skip_vas: &[u64],
        no_direct: &[u64],
        code: (u64, u64),
    ) -> usize {
        let mut at = Vec::with_capacity(recs.len());
        let mut size = 0usize;
        for r in recs {
            at.push(size);
            size += (r.code.len() + 15) & !15;
        }
        if size == 0 {
            return 0;
        }
        // Called straight only if what the call table holds for it will always be this code.
        let direct: HashMap<u64, usize> = recs
            .iter()
            .zip(&at)
            .filter(|(r, _)| r.flags & FLAG_EH == 0 && !skip_vas.contains(&r.va) && !no_direct.contains(&r.va))
            .map(|(r, &o)| (r.va, o))
            .collect();
        if recs.iter().any(|r| r.calls.iter().any(|c| c.1 < code.0 || c.1 >= code.1 || (c.1 - code.0) % 16 != 0)) {
            return 0;
        }
        let plan = Plan::new(direct, recs.iter().flat_map(|r| r.calls.iter().map(|c| c.1)), size);
        if !plan.reaches() {
            crate::jit_log(&format!("[jit] the cache is too big to link ({} MB): not used", plan.size >> 20));
            return 0;
        }
        let base = arena.emit_bulk(plan.size, |out| {
            for (r, &o) in recs.iter().zip(&at) {
                let dst = &mut out[o..o + r.code.len()];
                dst.copy_from_slice(&d[r.code.clone()]);
                let _ = patch_relocs(dst, &r.relocs);      // offsets and ids were checked in parse()
                for &(off, va) in &r.calls {
                    plan.patch(out, o + off as usize, va);
                }
            }
            plan.write_stubs(out, code.0);
        });
        let Ok(base) = base else { return 0 };
        for (r, &o) in recs.iter().zip(&at) {
            if skip_vas.contains(&r.va) {
                continue;
            }
            let func: SeNtFn64 = unsafe { core::mem::transmute(base.add(o)) };
            let has_eh = (r.flags & FLAG_EH) != 0;
            nt_table.insert_tagged(r.va, func, has_eh);
            crate::call_table_set(r.va, func, has_eh);
        }
        recs.len()
    }

    pub fn append(&self, va: u64, flags: u32, unpatched: &CompiledCode) {
        let Ok(mut guard) = self.writer.lock() else { return };
        let Some(ref mut f) = *guard else { return };
        let mut buf = Vec::with_capacity(RECORD_LEN + unpatched.relocs.len() * 8 + unpatched.bytes.len());
        push_record(&mut buf, va, flags, unpatched);
        if f.write_all(&buf).is_err() {
            *guard = None;
        }
    }
}

/// A complete cache being written, under a temporary name until `finish`.
pub struct FullWriter {
    file: std::io::BufWriter<File>,
    part: PathBuf,
    path: PathBuf,
    pe_size: u64,
    buf: Vec<u8>,
}

impl FullWriter {
    pub fn create(dir: &Path, pe_sha16: &str, pe_size: u64) -> std::io::Result<Self> {
        fs::create_dir_all(dir)?;
        let path = cache_path(dir, pe_sha16);
        let part = path.with_extension("part");
        let mut file = std::io::BufWriter::with_capacity(1 << 20, File::create(&part)?);
        file.write_all(&header(pe_size, 0))?;
        Ok(Self { file, part, path, pe_size, buf: Vec::new() })
    }

    pub fn add(&mut self, va: u64, flags: u32, code: &CompiledCode) -> std::io::Result<()> {
        self.buf.clear();
        push_record(&mut self.buf, va, flags, code);
        self.file.write_all(&self.buf)
    }

    /// Mark it complete, put it in place and drop the files of other versions.
    pub fn finish(mut self) -> std::io::Result<()> {
        self.file.flush()?;
        let mut f = self.file.into_inner().map_err(|e| e.into_error())?;
        f.seek(SeekFrom::Start(0))?;
        f.write_all(&header(self.pe_size, FLAG_COMPLETE))?;
        f.sync_all()?;
        fs::rename(&self.part, &self.path)?;
        if let Some(Ok(dir)) = self.path.parent().map(fs::read_dir) {
            for e in dir.flatten() {
                let n = e.file_name();
                if n.to_string_lossy().starts_with("mewjit-") && e.path() != self.path {
                    let _ = fs::remove_file(e.path());
                }
            }
        }
        Ok(())
    }

    pub fn abandon(self) {
        let _ = fs::remove_file(&self.part);
    }
}
