//! Translate the whole game at once, with every core, before the first start: no waiting and no stutter later.
//! The list of functions comes from the program itself: its unwind table, and every other address that the code calls
//! or that a table of pointers names.

use crate::cache::{FullWriter, FLAG_EH};
use crate::decoder::{decode_function, MappedPe, CHUNK_INSNS as MAX_PIECE};
use crate::lower;
use iced_x86::{FlowControl, Mnemonic, OpKind};
use std::collections::HashSet;
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::Mutex;

/// Lay a PE file out in memory as the loader does.
pub fn map_file(file: &[u8]) -> Option<(u64, Vec<u8>)> {
    let u32at = |o: usize| Some(u32::from_le_bytes(file.get(o..o + 4)?.try_into().ok()?) as usize);
    let u16at = |o: usize| Some(u16::from_le_bytes(file.get(o..o + 2)?.try_into().ok()?) as usize);
    let pe = u32at(0x3c)?;
    let opt = pe + 24;
    if file.get(pe..pe + 4)? != b"PE\0\0" || u16at(opt)? != 0x20b {
        return None;
    }
    let base = u64::from_le_bytes(file.get(opt + 24..opt + 32)?.try_into().ok()?);
    let (size, hdr) = (u32at(opt + 56)?, u32at(opt + 60)?);
    if size > 1 << 30 || hdr > size {
        return None;
    }
    let mut img = vec![0u8; size];
    img[..hdr].copy_from_slice(file.get(..hdr)?);
    for s in 0..u16at(pe + 6)? {
        let o = opt + u16at(pe + 20)? + s * 40;
        let (va, raw, off) = (u32at(o + 12)?, u32at(o + 16)?, u32at(o + 20)?);
        let n = raw.min(size.checked_sub(va)?);
        img[va..va + n].copy_from_slice(file.get(off..off + n)?);
    }
    Some((base, img))
}

/// First addresses to translate: every function of the unwind table, and the aligned code addresses found in data
/// (virtual tables, callbacks) that are outside it.
pub(crate) fn seeds(pe: &MappedPe) -> Vec<u64> {
    let mut set: HashSet<u64> = HashSet::with_capacity(pe.pdata.len() * 2);
    for &(lo, _) in &pe.pdata {
        if pe.pdata_range_for(lo).is_some_and(|r| r.0 == lo) {
            set.insert(lo);
        }
    }
    let all = unsafe { core::slice::from_raw_parts(pe.bytes, pe.size) };
    let data = ((pe.code_hi - pe.base) as usize + 7) & !7;
    for w in all[data.min(pe.size)..].chunks_exact(8) {
        let v = u64::from_le_bytes(w.try_into().unwrap());
        if v % 16 == 0 && pe.contains_code(v) && pe.pdata_range_for(v).is_none() {
            set.insert(v);
        }
    }
    let mut v: Vec<u64> = set.into_iter().collect();
    // the longest first: one left for the end would keep a single core busy
    v.sort_unstable_by_key(|&va| (core::cmp::Reverse(pe.pdata_range_for(va).map_or(0, |r| (r.1 - r.0) >> 16)), va));
    v
}

pub struct Outcome {
    pub functions: usize,
    pub failed: usize,
    pub code_bytes: usize,
}

/// `progress(done, total)` returns false to stop. The result is `None` if it was stopped or could not be written.
pub fn run(
    pe: &MappedPe,
    sha16: &str,
    dir: &Path,
    threads: usize,
    isa: &'static dyn cranelift_codegen::isa::TargetIsa,
    progress: &(dyn Fn(usize, usize) -> bool + Sync),
) -> Option<Outcome> {
    let out = Mutex::new(FullWriter::create(dir, sha16, pe.size as u64).ok()?);
    let stop = AtomicBool::new(false);
    let (failed, bytes) = (AtomicUsize::new(0), AtomicUsize::new(0));
    let mut seen: HashSet<u64> = HashSet::new();
    let mut batch = seeds(pe);
    seen.extend(&batch);
    let (mut before, mut total) = (0, batch.len());
    while !batch.is_empty() && !stop.load(Ordering::Relaxed) {
        let next = AtomicUsize::new(0);
        let found: Mutex<Vec<u64>> = Mutex::new(Vec::new());
        std::thread::scope(|s| {
            for _ in 0..threads.max(1) {
                // Cranelift recurses on big functions
                let b = std::thread::Builder::new().stack_size(16 << 20).name("translate".into());
                let _ = b.spawn_scoped(s, || {
                    let mut mine = Vec::new();
                    loop {
                        let i = next.fetch_add(1, Ordering::Relaxed);
                        let Some(&va) = batch.get(i) else { break };
                        if stop.load(Ordering::Relaxed) {
                            break;
                        }
                        let code = decode_function(pe, va, 0).and_then(|d| {
                            for ins in d.instructions.values() {
                                let near = matches!(ins.op0_kind(), OpKind::NearBranch64)
                                    && matches!(ins.flow_control(), FlowControl::Call | FlowControl::UnconditionalBranch | FlowControl::ConditionalBranch);
                                let t = if near {
                                    ins.near_branch_target()
                                } else if ins.mnemonic() == Mnemonic::Lea && ins.is_ip_rel_memory_operand() {
                                    let t = ins.ip_rel_memory_address();
                                    // data in the code section is also named with LEA
                                    if t % 16 != 0 || pe.pdata_range_for(t).is_some() { continue } else { t }
                                } else {
                                    continue;
                                };
                                if pe.contains_code(t) && (t < d.bound_lo || t >= d.bound_hi) {
                                    mine.push(t);
                                }
                            }
                            // a very long function comes in pieces: the rest starts where this one was cut
                            let cut = |t: u64| t >= d.bound_lo && t < d.bound_hi && !d.instructions.contains_key(&t);
                            mine.extend(d.block_starts.iter().copied().filter(|&t| cut(t)));
                            if d.instructions.len() >= MAX_PIECE {
                                mine.extend(d.instructions.values().filter(|i| i.flow_control() == FlowControl::Next).map(|i| i.next_ip()).filter(|&t| cut(t)));
                            }
                            lower::compile_function_for_isa(&d, 0, true, isa, true)
                        });
                        match code {
                            Ok(c) => {
                                bytes.fetch_add(c.bytes.len(), Ordering::Relaxed);
                                let flags = if pe.is_eh_entry(va) { FLAG_EH } else { 0 };
                                if out.lock().unwrap().add(va, flags, &c).is_err() {
                                    stop.store(true, Ordering::Relaxed);
                                }
                            }
                            Err(_) => {
                                failed.fetch_add(1, Ordering::Relaxed);
                            }
                        }
                        if i % 64 == 0 && !progress(before + i, total) {
                            stop.store(true, Ordering::Relaxed);
                        }
                    }
                    found.lock().unwrap().extend(mine);
                });
            }
        });
        before += batch.len();
        batch = found.into_inner().unwrap().into_iter().filter(|&t| seen.insert(t)).collect();
        batch.sort_unstable();
        total += batch.len();
    }
    let out = out.into_inner().unwrap();
    if stop.load(Ordering::Relaxed) {
        out.abandon();
        return None;
    }
    out.finish().ok()?;
    progress(total, total);
    Some(Outcome { functions: before, failed: failed.into_inner(), code_bytes: bytes.into_inner() })
}
