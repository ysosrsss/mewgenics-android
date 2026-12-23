//! Direct calls between translated functions. Translated ahead of time, a call to a known function is a plain `bl` (or
//! `call rel32`) with its distance left open; loading the cache fills it in, once every function has its place. A call
//! the host has a say in - the callee is replaced, skipped, has C++ landing pads or is not in the cache - goes to a
//! stub instead, which jumps through the call table like the calls of code translated while playing.

use std::collections::HashMap;
use std::sync::atomic::{AtomicUsize, Ordering};

pub const STUB_LEN: usize = 32;

/// Direct calls and stubs of the last load.
static COUNTS: (AtomicUsize, AtomicUsize) = (AtomicUsize::new(0), AtomicUsize::new(0));
pub fn counts() -> (usize, usize) {
    (COUNTS.0.load(Ordering::Relaxed), COUNTS.1.load(Ordering::Relaxed))
}

/// `bl to`, placed at `at`; `None` if it is out of reach (128 MB).
pub fn arm64_bl(at: u64, to: u64) -> Option<u32> {
    let d = to.wrapping_sub(at) as i64;
    (d % 4 == 0 && (-(1 << 27)..1 << 27).contains(&d)).then(|| 0x9400_0000 | ((d >> 2) as u32 & 0x03ff_ffff))
}

/// `x1 = va; jump to call_table[slot]`, with x0 = the register file. `slot` is a byte offset.
pub fn arm64_stub(va: u64, slot: u64) -> [u32; 8] {
    let part = |v: u64, n: u32| ((v >> (16 * n)) as u32 & 0xffff) << 5;
    let ldr_table = 0xf940_0000 | (crate::lower::CALL_TABLE_OFF as u32 / 8) << 10 | 16;
    [
        0xd280_0001 | part(va, 0),
        0xf2a0_0001 | part(va, 1),
        0xf2c0_0001 | part(va, 2),
        ldr_table,
        0xd280_0011 | part(slot, 0),
        0xf2a0_0011 | part(slot, 1),
        0xf871_6a10,
        0xd61f_0200,
    ]
}

/// The same for x86-64, for the tests on a computer: rdi = the register file, rsi = va.
fn x64_stub(va: u64, slot: u64) -> [u8; STUB_LEN] {
    let mut s = [0xccu8; STUB_LEN];
    s[..2].copy_from_slice(&[0x48, 0xbe]);
    s[2..10].copy_from_slice(&va.to_le_bytes());
    s[10..13].copy_from_slice(&[0x48, 0x8b, 0x87]);
    s[13..17].copy_from_slice(&(crate::lower::CALL_TABLE_OFF as u32).to_le_bytes());
    s[17..19].copy_from_slice(&[0xff, 0xa0]);
    s[19..23].copy_from_slice(&(slot as u32).to_le_bytes());
    s
}

/// Where the calls of one load go. Offsets are inside the block of code.
pub struct Plan {
    direct: HashMap<u64, usize>,
    stubs: HashMap<u64, usize>,
    /// Size of the block with the stubs.
    pub size: usize,
}

impl Plan {
    /// `direct`: functions that may be called straight, with their offsets. `calls`: every called address. The stubs go
    /// after `code_size`.
    pub fn new(direct: HashMap<u64, usize>, calls: impl Iterator<Item = u64>, code_size: usize) -> Self {
        let mut stubs = HashMap::new();
        let mut size = code_size;
        let mut n = 0;
        for va in calls {
            if direct.contains_key(&va) {
                n += 1;
            } else {
                stubs.entry(va).or_insert_with(|| {
                    size += STUB_LEN;
                    size - STUB_LEN
                });
            }
        }
        COUNTS.0.store(n, Ordering::Relaxed);
        COUNTS.1.store(stubs.len(), Ordering::Relaxed);
        Plan { direct, stubs, size }
    }

    /// Fill in the call at `at` (offset of its open field) to `va`.
    pub fn patch(&self, out: &mut [u8], at: usize, va: u64) {
        let to = self.direct.get(&va).or_else(|| self.stubs.get(&va)).copied().expect("every call was given to new()");
        let word = if cfg!(target_arch = "aarch64") {
            // `reaches` was checked for the whole block
            arm64_bl(at as u64, to as u64).expect("in reach")
        } else {
            (to as i64 - (at as i64 + 4)) as u32
        };
        out[at..at + 4].copy_from_slice(&word.to_le_bytes());
    }

    pub fn write_stubs(&self, out: &mut [u8], code_lo: u64) {
        for (&va, &at) in &self.stubs {
            let slot = (va - code_lo) / 2;
            let dst = &mut out[at..at + STUB_LEN];
            if cfg!(target_arch = "aarch64") {
                for (d, w) in dst.chunks_exact_mut(4).zip(arm64_stub(va, slot)) {
                    d.copy_from_slice(&w.to_le_bytes());
                }
            } else {
                dst.copy_from_slice(&x64_stub(va, slot));
            }
        }
    }

    /// Whether any call of the block can reach any place in it.
    pub fn reaches(&self) -> bool {
        self.size < 1 << 27
    }
}
