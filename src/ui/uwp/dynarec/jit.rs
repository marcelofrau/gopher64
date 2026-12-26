// UWP-PORT: VR4300 x86_64 multi-line block cache, superloop dispatcher, and telemetry. (D-23, D-26, D-27, D-28)

use crate::device;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
use super::arena::{CodeArena, SinglePageCode};
#[cfg(all(target_vendor = "uwp", target_os = "windows", target_arch = "x86_64"))]
use super::arena::{arena_flushes, arena_kb, rx_to_rw_state};
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
use super::emit_x64::{
    EmitLineGuard, FLAG_DELAY_INLINE_DONE, FLAG_LINK_BAIL, FLAG_PC_DIRECT, FLAG_SAVESTATE_LOADED,
    FLAG_STOP_CHAIN, RETIRED_MASK, emit_block, supported, take_branches,
};

static ENABLED: AtomicBool = AtomicBool::new(cfg!(target_vendor = "uwp"));
static NATIVE_CALLS: AtomicU64 = AtomicU64::new(0);
static FALLBACK_CALLS: AtomicU64 = AtomicU64::new(0);
static BLOCK_CALLS: AtomicU64 = AtomicU64::new(0);
static SUPERLOOP_ENTRIES: AtomicU64 = AtomicU64::new(0);
static MISS_EXITS: AtomicU64 = AtomicU64::new(0);
static COMPILED_BLOCKS: AtomicU64 = AtomicU64::new(0);
static CACHED_BLOCKS: AtomicU64 = AtomicU64::new(0);
// Keeps cold code inside each block, for live A/B runs (probe mode dynarec=2, D-44).
static MIXED_LAYOUT: AtomicBool = AtomicBool::new(false);
// Where VR4300 time goes, in rdtsc ticks scaled from one superloop entry in 16 (D-44):
// whole superloop, generated code, chained entries into generated code, I-cache line fills.
static LOOP_TSC: AtomicU64 = AtomicU64::new(0);
static NATIVE_TSC: AtomicU64 = AtomicU64::new(0);
static CHAIN_ENTRIES: AtomicU64 = AtomicU64::new(0);
static LINE_FILLS: AtomicU64 = AtomicU64::new(0);

#[cfg(target_vendor = "uwp")]
pub(super) fn time_counters() -> [u64; 4] {
    [&LOOP_TSC, &NATIVE_TSC, &CHAIN_ENTRIES, &LINE_FILLS].map(|c| c.load(Ordering::Relaxed))
}

static ICACHE_ANY_DIRTY: AtomicBool = AtomicBool::new(true);
static ICACHE_DIRTY_MASK: [AtomicU64; 8] = [const { AtomicU64::new(u64::MAX) }; 8];

#[inline]
pub fn notify_icache_line(line_index: usize) {
    let idx = line_index & 0x1FF;
    ICACHE_DIRTY_MASK[idx >> 6].fetch_or(1u64 << (idx & 63), Ordering::Relaxed);
    ICACHE_ANY_DIRTY.store(true, Ordering::Relaxed);
}

#[inline]
fn mark_all_icache_dirty() {
    for m in &ICACHE_DIRTY_MASK {
        m.store(u64::MAX, Ordering::Relaxed);
    }
    ICACHE_ANY_DIRTY.store(true, Ordering::Relaxed);
}

pub fn set_enabled(enabled: bool) {
    ENABLED.store(enabled, Ordering::Relaxed);
}

pub fn enabled() -> bool {
    ENABLED.load(Ordering::Relaxed)
}

#[inline]
pub(super) fn is_active_for(device: &device::Device) -> bool {
    enabled() && std::ptr::fn_addr_eq(device.cpu.instrs[13], ori as fn(&mut device::Device, u32))
}

pub fn native_calls() -> u64 {
    NATIVE_CALLS.load(Ordering::Relaxed)
}

pub fn fallback_calls() -> u64 {
    FALLBACK_CALLS.load(Ordering::Relaxed)
}

#[cfg(any(target_vendor = "uwp", test))]
pub fn block_calls() -> u64 {
    BLOCK_CALLS.load(Ordering::Relaxed)
}

#[cfg(any(target_vendor = "uwp", test))]
pub fn compiled_blocks() -> u64 {
    COMPILED_BLOCKS.load(Ordering::Relaxed)
}

pub fn reset_counters() {
    NATIVE_CALLS.store(0, Ordering::Relaxed);
    FALLBACK_CALLS.store(0, Ordering::Relaxed);
    BLOCK_CALLS.store(0, Ordering::Relaxed);
    SUPERLOOP_ENTRIES.store(0, Ordering::Relaxed);
    MISS_EXITS.store(0, Ordering::Relaxed);
    COMPILED_BLOCKS.store(0, Ordering::Relaxed);
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_set_enabled(enabled: u8) {
    set_enabled(enabled != 0);
    MIXED_LAYOUT.store(enabled == 2, Ordering::Relaxed);
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_enabled() -> u8 {
    u8::from(enabled())
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_native_calls() -> u64 {
    native_calls()
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_fallback_calls() -> u64 {
    fallback_calls()
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_block_calls() -> u64 {
    block_calls()
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_compiled_blocks() -> u64 {
    compiled_blocks()
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_superloop_entries() -> u64 {
    SUPERLOOP_ENTRIES.load(Ordering::Relaxed)
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_miss_exits() -> u64 {
    MISS_EXITS.load(Ordering::Relaxed)
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_cached_blocks() -> u64 {
    CACHED_BLOCKS.load(Ordering::Relaxed)
}

#[cfg(all(target_vendor = "uwp", target_os = "windows", target_arch = "x86_64"))]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_arena_kb() -> u64 {
    arena_kb()
}

#[cfg(all(target_vendor = "uwp", target_os = "windows", target_arch = "x86_64"))]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_arena_flushes() -> u64 {
    arena_flushes()
}

#[cfg(all(target_vendor = "uwp", target_os = "windows", target_arch = "x86_64"))]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_rx_to_rw() -> u64 {
    rx_to_rw_state()
}

pub fn run_cached_block(device: &mut device::Device, phys_address: u64) -> bool {
    #[cfg(all(target_os = "windows", target_arch = "x86_64"))]
    {
        if !enabled() || device.cpu.branch_state.state != device::cpu::State::Step {
            return false;
        }
        run_cached_superloop(device, phys_address, u64::MAX)
    }
    #[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
    {
        let _ = (device, phys_address);
        false
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[repr(C)]
#[derive(Clone, Copy)]
pub(super) struct JrCacheEntry {
    pub vpc: u64,
    pub target_rx: usize,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl JrCacheEntry {
    const EMPTY: Self = Self {
        vpc: u64::MAX,
        target_rx: 0,
    };
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[repr(C)]
pub(super) struct JitRunCtx {
    pub end_block_pc: u64,              // offset 0
    pub end_block_phys: u64,            // offset 8
    pub blocks_run: u32,                // offset 16
    pub _pad: u32,                      // offset 20
    pub line_sig: [u32; 512],           // offset 24 .. 2072
    pub jr_cache: [JrCacheEntry; 1024], // offset 2072 .. 18456
    pub event_tick: usize,              // offset 18456
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
pub(super) type NativeBlock = unsafe extern "system" fn(*mut device::Device, *mut JitRunCtx) -> u64;

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[derive(Clone, Copy)]
struct LinkSlot {
    target_pc: u64,
    target_phys: u64,
    hot_disp_rx: *const u8,
    tramp_rx: *const u8,
    tramp_disp_rx: *const u8,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
struct BlockLinkMeta {
    cross_line_entry_rx: *const u8,
    same_line_entry_rx: *const u8,
    num_lines: u8,
    first_line: u16,
    first_tag: u32,
    last_line: u16,
    last_tag: u32,
    links: [Option<LinkSlot>; 2],
    bound_targets: [*const u8; 2],
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const FAST_MAP_BITS: usize = 12;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const FAST_MAP_LEN: usize = 1 << FAST_MAP_BITS; // 4,096 L1 slots * 80B = 320 KiB (fits inside Zen 2 512 KiB L2!)
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
// Let small blocks use the remaining space in the fixed code arena.
const MAX_CACHED_BLOCKS: usize = 98_304;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const MAX_CHAINED_BLOCKS: usize = 256;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const MAX_SPAN_LINES: usize = 4; // Up to 32 instructions across 4 warm same-page i-cache lines

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn hash_icache_words(words: &[u32; 8]) -> u64 {
    let w0 = u64::from(words[0]) | (u64::from(words[1]) << 32);
    let w1 = u64::from(words[2]) | (u64::from(words[3]) << 32);
    let w2 = u64::from(words[4]) | (u64::from(words[5]) << 32);
    let w3 = u64::from(words[6]) | (u64::from(words[7]) << 32);
    let mut h = w0
        .wrapping_mul(0x9E37_79B9_7F4A_7C15)
        .wrapping_add(w1.wrapping_mul(0xBF58_476D_1CE4_E5B9))
        ^ w2.wrapping_mul(0x94D0_49BB_1331_11EB)
            .wrapping_add(w3.wrapping_mul(0x517C_C1B7_2722_0A95));
    h ^= h >> 30;
    h.wrapping_mul(0xBF58_476D_1CE4_E5B9)
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[derive(Clone, Copy)]
struct LineSig {
    line_index: u16,
    tag_masked: u32,
    words_hash: u64,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl LineSig {
    const EMPTY: Self = Self {
        line_index: 0,
        tag_masked: u32::MAX,
        words_hash: 0,
    };
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[derive(Clone, Copy)]
struct CachedEntry {
    phys: u64,
    pc: u64,
    num_lines: u8,
    smc_strikes: u8,
    can_try_multiline: bool,
    cold_next_line: u16,
    cold_next_tag: u32,
    lines: [LineSig; MAX_SPAN_LINES],
    single_handler: Option<NativeBlock>,
    multi_handler: Option<NativeBlock>,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl CachedEntry {
    const EMPTY: Self = Self {
        phys: u64::MAX,
        pc: u64::MAX,
        num_lines: 0,
        smc_strikes: 0,
        can_try_multiline: false,
        cold_next_line: 0,
        cold_next_tag: 0,
        lines: [LineSig::EMPTY; MAX_SPAN_LINES],
        single_handler: None,
        multi_handler: None,
    };

    #[inline]
    fn fast_select(
        &self,
        icache: &[device::cache::ICache; 512],
        allow_multiline: bool,
    ) -> Option<NativeBlock> {
        if self.num_lines == 0 {
            return None;
        }
        // Line 0 valid+tag was already verified by run_cached_superloop; check SMC hash on line 0.
        if hash_icache_words(&icache[self.lines[0].line_index as usize].words)
            != self.lines[0].words_hash
        {
            return None;
        }
        if !allow_multiline {
            return self.single_handler;
        }
        if let Some(mh) = self.multi_handler {
            let mut all_warm = true;
            for k in 1..(self.num_lines as usize) {
                let sig = &self.lines[k];
                let ic = &icache[sig.line_index as usize];
                if !ic.valid || (ic.tag & 0x1FFF_FFFC) != sig.tag_masked {
                    all_warm = false;
                    break;
                }
                if hash_icache_words(&ic.words) != sig.words_hash {
                    // Actual SMC/overlay modification on a spanned line: force recompile.
                    return None;
                }
            }
            if all_warm {
                return Some(mh);
            }
            // Spanned line evicted from N64 16 KiB icache: use single_handler with zero recompilation!
            return self.single_handler;
        }
        if self.can_try_multiline {
            let next_ic = &icache[self.cold_next_line as usize];
            if next_ic.valid && (next_ic.tag & 0x1FFF_FFFC) == self.cold_next_tag {
                // Next line is now warm for the first time: slow path will compile multi_handler once.
                return None;
            }
        }
        self.single_handler
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn is_kseg0(pc: u64) -> bool {
    (pc & 0xFFFF_FFFF_E000_0000) == 0xFFFF_FFFF_8000_0000
}

// Line refilled at the end of a chain whose next instruction was then left to `cpu::run`. The
// interpreter pays for the same refill at the start of that instruction.
#[cfg(all(test, target_os = "windows", target_arch = "x86_64"))]
thread_local! {
    pub(super) static CHAIN_FILL: std::cell::Cell<Option<(usize, u64)>> =
        const { std::cell::Cell::new(None) };
}

/// Test switch for A/B runs: GOPHER64_D39_OFF lists the D-39 parts to disable.
#[cfg(all(test, target_os = "windows", target_arch = "x86_64"))]
pub(super) fn d39_off(part: &str) -> bool {
    static OFF: std::sync::LazyLock<String> =
        std::sync::LazyLock::new(|| std::env::var("GOPHER64_D39_OFF").unwrap_or_default());
    OFF.contains(part)
}
#[cfg(all(not(test), target_os = "windows", target_arch = "x86_64"))]
#[inline(always)]
pub(super) fn d39_off(_part: &str) -> bool {
    false
}

/// Same address classes the superloop resolves through `tlb_flat`.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
pub(super) fn is_mapped(pc: u64) -> bool {
    #[cfg(test)]
    {
        static OLD: std::sync::LazyLock<bool> =
            std::sync::LazyLock::new(|| std::env::var_os("GOPHER64_OLD_MAPPED_JR").is_some());
        if *OLD {
            return false;
        }
    }
    (pc & 0xC000_0000) != 0x8000_0000 && (pc >> 32) != 0x9000_0000
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
struct JitCache {
    fast_map: Box<[CachedEntry; FAST_MAP_LEN]>,
    blocks: rustc_hash::FxHashMap<(u64, u64), CachedEntry>,
    link_meta: rustc_hash::FxHashMap<usize, BlockLinkMeta>,
    run_ctx: Box<JitRunCtx>,
    arena: CodeArena,
    scratch_code: Vec<u8>,
    scratch_branches: Vec<(usize, usize)>,
    mixed_layout: bool,
    epoch: u64,
    tlb_generation: u64,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl JitCache {
    fn new() -> Self {
        mark_all_icache_dirty();
        Self {
            fast_map: vec![CachedEntry::EMPTY; FAST_MAP_LEN]
                .into_boxed_slice()
                .try_into()
                .unwrap_or_else(|_| unreachable!()),
            blocks: rustc_hash::FxHashMap::with_capacity_and_hasher(
                16384,
                rustc_hash::FxBuildHasher,
            ),
            link_meta: rustc_hash::FxHashMap::with_capacity_and_hasher(
                16384,
                rustc_hash::FxBuildHasher,
            ),
            run_ctx: Box::new(JitRunCtx {
                end_block_pc: 0,
                end_block_phys: 0,
                blocks_run: 0,
                _pad: 0,
                line_sig: [0; 512],
                jr_cache: [JrCacheEntry::EMPTY; 1024],
                event_tick: super::rsp_jit::event_tick as *const () as usize,
            }),
            arena: CodeArena::new(),
            scratch_code: Vec::with_capacity(1024),
            scratch_branches: Vec::new(),
            mixed_layout: false,
            epoch: 0,
            tlb_generation: 0,
        }
    }

    #[cfg(test)]
    fn clear_for_test(&mut self) {
        self.epoch = self.epoch.wrapping_add(1);
        self.fast_map.fill(CachedEntry::EMPTY);
        self.blocks.clear();
        self.link_meta.clear();
        self.run_ctx.jr_cache.fill(JrCacheEntry::EMPTY);
        mark_all_icache_dirty();
        CACHED_BLOCKS.store(0, Ordering::Relaxed);
        self.arena.clear();
    }

    fn reset_on_capacity(&mut self) {
        self.epoch = self.epoch.wrapping_add(1);
        self.fast_map.fill(CachedEntry::EMPTY);
        self.blocks.clear();
        self.link_meta.clear();
        self.run_ctx.jr_cache.fill(JrCacheEntry::EMPTY);
        mark_all_icache_dirty();
        CACHED_BLOCKS.store(0, Ordering::Relaxed);
        self.arena.record_capacity_flush();
    }

    /// Line guards check physical tags only, so a remapped page must drop its virtual `jr_cache` keys.
    #[inline]
    fn sync_tlb_generation(&mut self) {
        let generation = super::tlb_flat::generation();
        if self.tlb_generation != generation {
            self.tlb_generation = generation;
            for entry in &mut self.run_ctx.jr_cache {
                if !is_kseg0(entry.vpc) {
                    *entry = JrCacheEntry::EMPTY;
                }
            }
        }
    }

    #[inline]
    fn sync_dirty_icache_sigs(&mut self, icache: &[device::cache::ICache; 512]) {
        if !ICACHE_ANY_DIRTY.swap(false, Ordering::Relaxed) {
            return;
        }
        for (grp, atom) in ICACHE_DIRTY_MASK.iter().enumerate() {
            let mut bits = atom.swap(0, Ordering::Relaxed);
            while bits != 0 {
                let bit = bits.trailing_zeros() as usize;
                bits &= bits - 1;
                let line_idx = grp * 64 + bit;
                self.run_ctx.line_sig[line_idx] = hash_icache_words(&icache[line_idx].words) as u32;
            }
        }
    }

    #[inline]
    fn fast_slot(pc: u64, phys_address: u64) -> usize {
        (((phys_address >> 2) ^ (pc >> 9)) as usize) & (FAST_MAP_LEN - 1)
    }

    fn compile_raw(
        &mut self,
        icache: &[device::cache::ICache; 512],
        pc: u64,
        phys_address: u64,
        gathered: &GatheredBlock,
    ) -> Option<NativeBlock> {
        #[cfg(test)]
        static LIMIT: std::sync::LazyLock<usize> = std::sync::LazyLock::new(|| {
            if std::env::var_os("GOPHER64_OLD_BLOCK_LIMIT").is_some() { 65_536 } else { MAX_CACHED_BLOCKS }
        });
        #[cfg(test)]
        let limit = *LIMIT;
        #[cfg(not(test))]
        let limit = MAX_CACHED_BLOCKS;
        if self.blocks.len() >= limit || self.arena.is_full() {
            self.reset_on_capacity();
        }
        let mut guards = [EmitLineGuard {
            line_index: 0,
            tag_masked: 0,
            words_sig32: 0,
        }; MAX_SPAN_LINES];
        let n_lines = gathered.num_lines as usize;
        for (dst, sig) in guards[..n_lines].iter_mut().zip(&gathered.lines[..n_lines]) {
            let sig32 = hash_icache_words(&icache[sig.line_index as usize].words) as u32;
            self.run_ctx.line_sig[sig.line_index as usize] = sig32;
            *dst = EmitLineGuard {
                line_index: sig.line_index,
                tag_masked: sig.tag_masked,
                words_sig32: sig32,
            };
        }

        self.scratch_code.clear();
        self.scratch_branches = take_branches(std::mem::take(&mut self.scratch_branches));
        let mut info = emit_block(
            &mut self.scratch_code,
            pc,
            phys_address,
            &gathered.opcodes[..gathered.op_len],
            &guards[..n_lines],
        );
        if self.scratch_code.len() > 65536 {
            return None;
        }
        self.scratch_branches = take_branches(std::mem::take(&mut self.scratch_branches));
        if self.mixed_layout {
            info.cold = self.scratch_code.len()..self.scratch_code.len();
        }
        let (ptr, tail_shift) = match self.arena.publish_split(
            &mut self.scratch_code,
            &info.cold,
            &self.scratch_branches,
        ) {
            Ok(published) => published,
            Err(_) if self.arena.is_full() => {
                self.reset_on_capacity();
                self.arena
                    .publish_split(&mut self.scratch_code, &info.cold, &self.scratch_branches)
                    .ok()?
            }
            Err(_) => return None,
        };
        COMPILED_BLOCKS.fetch_add(1, Ordering::Relaxed);

        let mut links: [Option<LinkSlot>; 2] = [None, None];
        for (dst, raw_opt) in links.iter_mut().zip(info.links) {
            if let Some(raw) = raw_opt {
                *dst = Some(LinkSlot {
                    target_pc: raw.target_pc,
                    target_phys: raw.target_phys,
                    hot_disp_rx: unsafe { ptr.add(raw.hot_disp_off) },
                    tramp_rx: unsafe { ptr.add(raw.tramp_off - tail_shift) },
                    tramp_disp_rx: unsafe { ptr.add(raw.tramp_disp_off - tail_shift) },
                });
            }
        }
        let cross_line_entry_rx = unsafe { ptr.add(info.cross_line_entry_off) };
        let same_line_entry_rx = unsafe { ptr.add(info.same_line_entry_off) };
        let rust_entry_rx = unsafe { ptr.add(info.rust_entry_off) };
        let first_sig = gathered.lines[0];
        let last_sig = gathered.lines[n_lines.saturating_sub(1)];
        self.link_meta.insert(
            rust_entry_rx as usize,
            BlockLinkMeta {
                cross_line_entry_rx,
                same_line_entry_rx,
                num_lines: gathered.num_lines,
                first_line: first_sig.line_index,
                first_tag: first_sig.tag_masked,
                last_line: last_sig.line_index,
                last_tag: last_sig.tag_masked,
                links,
                bound_targets: [std::ptr::null(), std::ptr::null()],
            },
        );

        // SAFETY: arena.publish finalized W^X RX protection and flushed instruction cache.
        Some(unsafe { std::mem::transmute::<*const u8, NativeBlock>(rust_entry_rx) })
    }

    fn try_link_edge(
        &mut self,
        end_pc: u64,
        end_phys: u64,
        next_pc: u64,
        next_phys: u64,
        next_handler: NativeBlock,
    ) {
        let Some((next_cross, next_same, next_nlines, next_line0, next_tag0)) =
            self.link_meta.get(&(next_handler as usize)).map(|m| {
                (
                    m.cross_line_entry_rx,
                    m.same_line_entry_rx,
                    m.num_lines,
                    m.first_line,
                    m.first_tag,
                )
            })
        else {
            return;
        };
        let Some(end_entry) = self.blocks.get(&(end_phys, end_pc)).copied() else {
            return;
        };
        for h in [end_entry.multi_handler, end_entry.single_handler]
            .into_iter()
            .flatten()
        {
            if let Some(meta) = self.link_meta.get_mut(&(h as usize)) {
                let target_rx = if next_nlines == 1
                    && next_line0 == meta.last_line
                    && next_tag0 == meta.last_tag
                {
                    next_same
                } else {
                    next_cross
                };
                for (slot_opt, bound) in meta.links.iter().zip(meta.bound_targets.iter_mut()) {
                    if let Some(slot) = slot_opt
                        && slot.target_pc == next_pc
                        && slot.target_phys == next_phys
                        && *bound != target_rx
                        && self.arena.patch_rel32(slot.tramp_disp_rx, target_rx)
                        && self.arena.patch_rel32(slot.hot_disp_rx, slot.tramp_rx)
                    {
                        *bound = target_rx;
                    }
                }
            }
        }
    }

    #[inline]
    fn lookup_or_compile(
        &mut self,
        icache: &[device::cache::ICache; 512],
        pc: u64,
        phys_address: u64,
        allow_multiline: bool,
    ) -> Option<NativeBlock> {
        let slot = Self::fast_slot(pc, phys_address);
        let fast = &self.fast_map[slot];
        if fast.phys == phys_address
            && fast.pc == pc
            && let Some(handler) = fast.fast_select(icache, allow_multiline)
        {
            return Some(handler);
        }

        let key = (phys_address, pc);
        let mut prev_strikes = 0u8;
        if let Some(existing) = self.blocks.get(&key).copied() {
            if existing.smc_strikes >= 8 {
                // Hotspot modified >8 times dynamically: run in interpreter instead of W^X syscalls.
                return None;
            }
            if existing.lines[0].words_hash
                == hash_icache_words(&icache[existing.lines[0].line_index as usize].words)
            {
                if let Some(handler) = existing.fast_select(icache, allow_multiline) {
                    self.fast_map[slot] = existing;
                    return Some(handler);
                }
                let mut updated = existing;
                // Check if multi_handler was invalidated by SMC on a spanned line (1..num_lines).
                let mut multi_smc = false;
                if updated.multi_handler.is_some() {
                    for k in 1..(updated.num_lines as usize) {
                        let sig = &updated.lines[k];
                        let ic = &icache[sig.line_index as usize];
                        if ic.valid
                            && (ic.tag & 0x1FFF_FFFC) == sig.tag_masked
                            && hash_icache_words(&ic.words) != sig.words_hash
                        {
                            multi_smc = true;
                            break;
                        }
                    }
                }
                if multi_smc {
                    updated.smc_strikes = updated.smc_strikes.saturating_add(1);
                    updated.multi_handler = None;
                    updated.num_lines = 1;
                    updated.can_try_multiline = false;
                }
                if allow_multiline && updated.multi_handler.is_none() && updated.can_try_multiline {
                    let gathered = gather_block_words(icache, pc, phys_address, true)?;
                    updated.can_try_multiline = false;
                    if gathered.num_lines > 1 {
                        let epoch_before = self.epoch;
                        let mh = self.compile_raw(icache, pc, phys_address, &gathered)?;
                        if self.epoch != epoch_before {
                            updated.single_handler = None;
                        }
                        updated.num_lines = gathered.num_lines;
                        updated.lines = gathered.lines;
                        updated.multi_handler = Some(mh);
                        self.blocks.insert(key, updated);
                        CACHED_BLOCKS.store(self.blocks.len() as u64, Ordering::Relaxed);
                        self.fast_map[slot] = updated;
                        return Some(mh);
                    }
                }
                if let Some(sh) = updated.single_handler {
                    self.blocks.insert(key, updated);
                    self.fast_map[slot] = updated;
                    return Some(sh);
                }
                // Compile 1-line fallback once so N64 16 KiB icache evictions never recompile again!
                let single = gather_block_words(icache, pc, phys_address, false)?;
                let epoch_before = self.epoch;
                let sh = self.compile_raw(icache, pc, phys_address, &single)?;
                if self.epoch != epoch_before {
                    updated.multi_handler = None;
                    updated.num_lines = 1;
                    updated.lines = single.lines;
                    updated.can_try_multiline = allow_multiline && single.stopped_at_cold_line;
                    updated.cold_next_line = single.cold_next_line;
                    updated.cold_next_tag = single.cold_next_tag;
                }
                updated.single_handler = Some(sh);
                self.blocks.insert(key, updated);
                CACHED_BLOCKS.store(self.blocks.len() as u64, Ordering::Relaxed);
                self.fast_map[slot] = updated;
                return Some(sh);
            }
            prev_strikes = existing.smc_strikes.saturating_add(1);
            if prev_strikes >= 8 {
                let mut retired_smc = existing;
                retired_smc.smc_strikes = prev_strikes;
                retired_smc.single_handler = None;
                retired_smc.multi_handler = None;
                self.blocks.insert(key, retired_smc);
                self.fast_map[slot] = CachedEntry::EMPTY;
                return None;
            }
        }

        let gathered = gather_block_words(icache, pc, phys_address, allow_multiline)?;
        let handler = self.compile_raw(icache, pc, phys_address, &gathered)?;
        let is_multi = gathered.num_lines > 1;
        let entry = CachedEntry {
            phys: phys_address,
            pc,
            num_lines: gathered.num_lines,
            smc_strikes: prev_strikes,
            can_try_multiline: allow_multiline && !is_multi && gathered.stopped_at_cold_line,
            cold_next_line: gathered.cold_next_line,
            cold_next_tag: gathered.cold_next_tag,
            lines: gathered.lines,
            single_handler: (!is_multi).then_some(handler),
            multi_handler: is_multi.then_some(handler),
        };
        self.blocks.insert(key, entry);
        CACHED_BLOCKS.store(self.blocks.len() as u64, Ordering::Relaxed);
        self.fast_map[slot] = entry;
        Some(handler)
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
struct GatheredBlock {
    opcodes: [u32; MAX_SPAN_LINES * 8],
    op_len: usize,
    num_lines: u8,
    stopped_at_cold_line: bool,
    cold_next_line: u16,
    cold_next_tag: u32,
    lines: [LineSig; MAX_SPAN_LINES],
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn gather_block_words(
    icache: &[device::cache::ICache; 512],
    pc: u64,
    phys_address: u64,
    allow_multiline: bool,
) -> Option<GatheredBlock> {
    let first_word_idx = ((phys_address >> 2) & 7) as usize;
    let min_len = if first_word_idx == 7 { 1 } else { 2 };
    let page_base = phys_address & !0xFFF;
    let max_lines = if allow_multiline { MAX_SPAN_LINES } else { 1 };

    let mut out = GatheredBlock {
        opcodes: [0; MAX_SPAN_LINES * 8],
        op_len: 0,
        num_lines: 0,
        stopped_at_cold_line: false,
        cold_next_line: 0,
        cold_next_tag: 0,
        lines: [LineSig::EMPTY; MAX_SPAN_LINES],
    };

    let mut cur_line_phys = phys_address & !0x1F;
    let mut start_in_line = first_word_idx;
    let mut need_delay_only = false;

    for span in 0..max_lines {
        if span > 0 && (cur_line_phys & !0xFFF) != page_base {
            break; // Never cross a 4 KiB physical/virtual page inside one compiled block.
        }
        // The icache is virtually indexed (cache::icache_line); bits 12-13 come from the virtual PC.
        let line_idx = device::cache::icache_line((pc & 0x3000) | (cur_line_phys & 0xFFF));
        let tag_masked = (cur_line_phys & !0xFFF) as u32;
        let ic = &icache[line_idx];
        if span > 0 && (!ic.valid || (ic.tag & 0x1FFF_FFFC) != tag_masked) {
            out.stopped_at_cold_line = true;
            out.cold_next_line = line_idx as u16;
            out.cold_next_tag = tag_masked;
            break;
        }

        let words = ic.words;
        let mut used_this_line = false;

        if need_delay_only {
            if let Some(delay_op) = supported(words[0])
                && words[0] != 0x4200_0018
                && !delay_op.is_branch()
                && delay_op != super::emit_x64::BlockOp::Cache
            {
                out.opcodes[out.op_len] = words[0];
                out.op_len += 1;
                used_this_line = true;
            }
            if used_this_line {
                out.lines[out.num_lines as usize] = LineSig {
                    line_index: line_idx as u16,
                    tag_masked,
                    words_hash: hash_icache_words(&words),
                };
                out.num_lines += 1;
            }
            break;
        }

        let mut hit_terminator = false;
        for w_idx in start_in_line..8 {
            let word = words[w_idx];
            let Some(op) = supported(word) else {
                hit_terminator = true;
                break;
            };
            out.opcodes[out.op_len] = word;
            out.op_len += 1;
            used_this_line = true;

            if word == 0x4200_0018 {
                hit_terminator = true;
                break;
            }
            if op.is_branch() {
                if w_idx + 1 < 8 {
                    if let Some(delay_op) = supported(words[w_idx + 1])
                        && words[w_idx + 1] != 0x4200_0018
                        && !delay_op.is_branch()
                && delay_op != super::emit_x64::BlockOp::Cache
                    {
                        out.opcodes[out.op_len] = words[w_idx + 1];
                        out.op_len += 1;
                    }
                    hit_terminator = true;
                } else {
                    // Branch sits at word 7 of this i-cache line: fetch its delay slot from word 0 of next warm line!
                    need_delay_only = true;
                }
                break;
            }
        }

        if used_this_line {
            out.lines[out.num_lines as usize] = LineSig {
                line_index: line_idx as u16,
                tag_masked,
                words_hash: hash_icache_words(&words),
            };
            out.num_lines += 1;
        }

        if hit_terminator {
            break;
        }
        cur_line_phys += 32;
        start_in_line = 0;
    }

    (out.op_len >= min_len).then_some(out)
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
thread_local! {
    static JIT_CACHE: std::cell::RefCell<JitCache> = std::cell::RefCell::new(JitCache::new());
}

#[cfg(all(test, target_os = "windows", target_arch = "x86_64"))]
pub(super) fn clear_block_cache() {
    JIT_CACHE.with_borrow_mut(JitCache::clear_for_test);
}

#[cfg(all(test, target_os = "windows", target_arch = "x86_64"))]
pub(super) fn cached_block_for_test(
    pc: u64,
    phys_address: u64,
    first: usize,
    words: [u32; 8],
) -> Option<NativeBlock> {
    let mut icache = [device::cache::ICache {
        valid: false,
        tag: 0,
        index: 0,
        words: [0; 8],
        instruction: [device::cop0::reserved; 8],
    }; 512];
    let line_idx = ((phys_address >> 5) & 0x1FF) as usize;
    icache[line_idx].valid = true;
    icache[line_idx].tag = (phys_address & !0xFFF) as u32;
    icache[line_idx].words = words;
    let _ = first;
    JIT_CACHE.with_borrow_mut(|cache| cache.lookup_or_compile(&icache, pc, phys_address, false))
}

#[cfg(all(test, target_os = "windows", target_arch = "x86_64"))]
pub(super) fn is_supported_alu(opcode: u32) -> bool {
    supported(opcode).is_some_and(|op| op.is_inline())
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline(never)]
pub(super) fn fill_jit_line(device: &mut device::Device, index: usize, phys: u64) {
    #[cfg(test)]
    {
        static WORD_READS: std::sync::LazyLock<bool> = std::sync::LazyLock::new(|| {
            std::env::var_os("GOPHER64_WORD_REFILL").is_some()
        });
        if *WORD_READS {
            device::cache::icache_fill(device, index, phys);
            return;
        }
    }
    let tag = (phys & !0xfff) as u32;
    let address = (tag | u32::from(device.memory.icache[index].index)) & 0x1fff_fffc;
    let offset = address as usize & device::rdram::RDRAM_MASK;
    let read = device.memory.memory_map_read[(address >> 16) as usize];
    if offset & 31 != 0 || offset + 32 > device.rdram.mem.len()
        || !std::ptr::fn_addr_eq(
            read,
            device::rdram::read_mem as fn(&mut device::Device, u64, device::memory::AccessSize) -> u32,
        )
    {
        device::cache::icache_fill(device, index, phys);
        return;
    }

    // One aligned conflict check covers all eight words. Preserve upstream per-word rounding.
    device::cop0::add_cycles(device, 8 + (device::rdram::rdram_calculate_cycles(32) / 8) * 8);
    crate::ui::video::check_rdram_read(offset as u32, 32);
    let bytes = &device.rdram.mem[offset..offset + 32];
    let words = std::array::from_fn(|i| {
        u32::from_ne_bytes(bytes[i * 4..i * 4 + 4].try_into().unwrap())
    });
    let instruction = words.map(|word| device::cpu::decode_opcode(device, word));
    let line = &mut device.memory.icache[index];
    line.valid = true;
    line.tag = tag;
    line.words = words;
    line.instruction = instruction;
    // The caller immediately refreshes line_sig, so no deferred notification is needed.
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn run_cached_superloop(device: &mut device::Device, initial_phys: u64, budget: u64) -> bool {
    use device::cache::icache_hit;

    device.cpu.gpr[0] = 0;
    super::tlb_flat::ensure_built(device);

    let mut cur_pc = device.cpu.pc;
    let mut cur_phys = initial_phys;
    let mut cur_page_vpc = cur_pc & !0xFFF;
    let mut cur_page_phys = cur_phys & !0xFFF;
    let allow_multiline = device.cpu.running;

    let mut total_retired: u64 = 0;
    let mut total_blocks: u64 = 0;
    let mut pending_prev_end: Option<(u64, u64)> = None;

    const STRIDE: u64 = 16;
    // SAFETY: rdtsc is available on every x86_64 target.
    let tsc = || unsafe { core::arch::x86_64::_rdtsc() };
    let sample = SUPERLOOP_ENTRIES.load(Ordering::Relaxed).is_multiple_of(STRIDE);
    let started = if sample { tsc() } else { 0 };
    let mut native_tsc = 0;
    let mut entries = 0;
    let mut fills = 0;

    // Borrow JIT_CACHE once outside the 256-block superloop (zero TLS / RefCell churn per block).
    JIT_CACHE.with_borrow_mut(|cache| {
        cache.sync_dirty_icache_sigs(&device.memory.icache);
        cache.sync_tlb_generation();
        let mixed = MIXED_LAYOUT.load(Ordering::Relaxed);
        if cache.mixed_layout != mixed {
            cache.mixed_layout = mixed;
            cache.reset_on_capacity();
            cache.sync_dirty_icache_sigs(&device.memory.icache);
        }

        for chain_idx in 0..MAX_CHAINED_BLOCKS {
            #[cfg(test)]
            CHAIN_FILL.set(None);
            let line_index = device::cache::icache_line(cur_pc);
            if !icache_hit(device, line_index, cur_phys) {
                // Same refill `cpu::run` would request on re-entry, at the same guest cycle.
                if chain_idx > 0 && d39_off("fill") {
                    break;
                }
                #[cfg(test)]
                if chain_idx > 0 {
                    CHAIN_FILL.set(Some((line_index, cur_phys)));
                }
                // Blocks that evict each other's lines would only relink and bail again.
                pending_prev_end = None;
                fills += 1;
                fill_jit_line(device, line_index, cur_phys);
                cache.run_ctx.line_sig[line_index] =
                    hash_icache_words(&device.memory.icache[line_index].words) as u32;
            }

            let Some(handler) =
                cache.lookup_or_compile(&device.memory.icache, cur_pc, cur_phys, allow_multiline)
            else {
                break;
            };

            if allow_multiline {
                if let Some((prev_end_pc, prev_end_phys)) = pending_prev_end.take() {
                    cache.try_link_edge(prev_end_pc, prev_end_phys, cur_pc, cur_phys, handler);
                }
                // Populate `jr_cache` so `jr $ra` and cross-page jumps stay inside native x86_64!
                if (is_kseg0(cur_pc) || is_mapped(cur_pc))
                    && let Some(meta) = cache.link_meta.get(&(handler as usize))
                {
                    let jr_idx = ((cur_pc >> 2) & 0x3FF) as usize;
                    cache.run_ctx.jr_cache[jr_idx] = JrCacheEntry {
                        vpc: cur_pc,
                        target_rx: meta.cross_line_entry_rx as usize,
                    };
                }
            }

            #[cfg(test)]
            CHAIN_FILL.set(None);
            cache.run_ctx.end_block_pc = cur_pc;
            cache.run_ctx.end_block_phys = cur_phys;
            cache.run_ctx.blocks_run = 1;
            let ctx_ptr: *mut JitRunCtx = &mut *cache.run_ctx;

            // SAFETY: handler is an ABI-compatible W^X function operating on `device`; no helper accesses JIT_CACHE.
            entries += 1;
            let entered = if sample { tsc() } else { 0 };
            let raw_ret64 = unsafe { handler(std::ptr::from_mut(device), ctx_ptr) };
            if sample {
                native_tsc += tsc().wrapping_sub(entered);
            }
            let raw_ret = raw_ret64 as u32;
            let extra_loop_retired = raw_ret64 >> 32;
            let retired = (raw_ret & RETIRED_MASK) as u64;
            let end_block_pc = cache.run_ctx.end_block_pc;
            let end_block_phys = cache.run_ctx.end_block_phys;
            let blocks_run = cache.run_ctx.blocks_run;

            if (raw_ret & FLAG_LINK_BAIL) != 0 {
                if extra_loop_retired == 0 {
                    break;
                }
                total_retired += extra_loop_retired;
                total_blocks += u64::from(blocks_run);
                if device.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] > device.cpu.next_event_count
                {
                    device::events::trigger_event(device);
                    let Some(slot) = resume_chain(device, end_block_pc, end_block_phys) else {
                        break;
                    };
                    total_retired += slot;
                    cache.sync_dirty_icache_sigs(&device.memory.icache);
                } else {
                    pending_prev_end = Some((end_block_pc, end_block_phys));
                }
            } else {
                if retired == 0 {
                    break;
                }
                total_retired += retired + extra_loop_retired;
                total_blocks += u64::from(blocks_run);

                if (raw_ret & FLAG_SAVESTATE_LOADED) != 0 {
                    mark_all_icache_dirty();
                }

                let event_fired = finish_block(device, end_block_pc, end_block_phys, raw_ret);

                if !allow_multiline
                    || !device.cpu.running
                    || (raw_ret & (FLAG_STOP_CHAIN | FLAG_SAVESTATE_LOADED)) != 0
                    || !enabled()
                {
                    break;
                }
                if event_fired || device.cpu.branch_state.state != device::cpu::State::Step {
                    let Some(slot) = resume_chain(device, end_block_pc, end_block_phys) else {
                        break;
                    };
                    total_retired += slot;
                    cache.sync_dirty_icache_sigs(&device.memory.icache);
                } else {
                    pending_prev_end = Some((end_block_pc, end_block_phys));
                }
            }

            if cfg!(test) && total_retired >= budget {
                break;
            }
            let next_pc = device.cpu.pc;
            let next_phys = if (next_pc ^ cur_page_vpc) < 0x1000 {
                cur_page_phys | (next_pc & 0xFFF)
            } else if (next_pc & 0xE000_0000) == 0x8000_0000 {
                let phys = next_pc & 0x1FFF_FFFF;
                cur_page_vpc = next_pc & !0xFFF;
                cur_page_phys = phys & !0xFFF;
                phys
            } else if (next_pc & 0xC000_0000) != 0x8000_0000
                && (next_pc >> 32) != 0x9000_0000
                && let Some(phys) = super::tlb_flat::lookup_read(device, next_pc)
            {
                cur_page_vpc = next_pc & !0xFFF;
                cur_page_phys = phys & !0xFFF;
                phys
            } else {
                break;
            };

            cur_pc = next_pc;
            cur_phys = next_phys;
        }
    });

    CHAIN_ENTRIES.fetch_add(entries, Ordering::Relaxed);
    LINE_FILLS.fetch_add(fills, Ordering::Relaxed);
    if sample && total_blocks != 0 {
        LOOP_TSC.fetch_add(tsc().wrapping_sub(started) * STRIDE, Ordering::Relaxed);
        NATIVE_TSC.fetch_add(native_tsc * STRIDE, Ordering::Relaxed);
    }
    if total_blocks == 0 {
        MISS_EXITS.fetch_add(1, Ordering::Relaxed);
        return false;
    }

    SUPERLOOP_ENTRIES.fetch_add(1, Ordering::Relaxed);
    NATIVE_CALLS.fetch_add(total_retired, Ordering::Relaxed);
    BLOCK_CALLS.fetch_add(total_blocks, Ordering::Relaxed);
    true
}

/// Lets the superloop continue after an event, or after a block that ended between a branch and its
/// delay slot. Runs that slot with the interpreter's own handler.
/// Returns the instructions retired here, or None when `cpu::run` must take over.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn resume_chain(device: &mut device::Device, block_pc: u64, block_phys: u64) -> Option<u64> {
    use device::cpu::State;
    #[cfg(test)]
    {
        static OLD: std::sync::LazyLock<bool> =
            std::sync::LazyLock::new(|| std::env::var_os("GOPHER64_OLD_EVENT_EXIT").is_some());
        // Headless harnesses have no renderer and drop this event between calls.
        if *OLD || device.cpu.events[device::events::EVENT_TYPE_UPDATE_SCREEN].enabled {
            return None;
        }
    }
    // A savestate loaded by the event leaves the flat page table unbuilt.
    if !device.cpu.running || !enabled() || device.cpu.cop0.tlb_flat.base == 0 {
        return None;
    }
    let pc = device.cpu.pc;
    match device.cpu.branch_state.state {
        State::Step => return Some(0),
        State::DelaySlotTaken | State::DelaySlotNotTaken
            if (pc ^ (block_pc & !0xFFF)) < 0x1000 => {}
        _ => return None,
    }
    let phys = (block_phys & !0xFFF) | (pc & 0xFFF);
    let line = device::cache::icache_line(pc);
    if !device::cache::icache_hit(device, line, phys) {
        return None; // Declining must leave no side effects, so `cpu::run` pays for the refill.
    }
    let item = ((phys >> 2) & 7) as usize;
    let opcode = device.memory.icache[line].words[item];
    // ALU ops and loads cannot change the TLB, load a savestate or stop the CPU.
    let allowed = supported(opcode)
        .is_some_and(|op| op.is_inline() || op == super::emit_x64::BlockOp::Load);
    if !allowed {
        return None;
    }
    // The slot retires alone, exactly as in `cpu::run`. If another event is due, leave after it.
    device.cpu.pc_phys = phys;
    // Installed ALU handlers count themselves, but the superloop already counts this slot.
    let counted = NATIVE_CALLS.load(Ordering::Relaxed);
    device.memory.icache[line].instruction[item](device, opcode);
    NATIVE_CALLS.store(counted, Ordering::Relaxed);
    device.cpu.gpr[0] = 0;
    device::cop0::add_cycles(device, 1);
    if finish_block(device, pc, phys, 1) {
        NATIVE_CALLS.fetch_add(1, Ordering::Relaxed);
        return None;
    }
    Some(1)
}

#[cfg(test)]
pub(super) fn bench_block(device: &mut device::Device, phys: u64, budget: u64) -> bool {
    #[cfg(all(target_os = "windows", target_arch = "x86_64"))]
    {
        enabled() && device.cpu.branch_state.state == device::cpu::State::Step
            && run_cached_superloop(device, phys, budget)
    }
    #[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
    {
        let _ = budget;
        run_cached_block(device, phys)
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn finish_block(device: &mut device::Device, block_pc: u64, block_phys: u64, raw_ret: u32) -> bool {
    use device::cpu::State;

    let retired = (raw_ret & RETIRED_MASK) as usize;
    if (raw_ret & FLAG_SAVESTATE_LOADED) == 0 {
        device.cpu.pc_phys = block_phys + retired.saturating_sub(1) as u64 * 4;
    }

    if (raw_ret & FLAG_PC_DIRECT) == 0 {
        if (raw_ret & FLAG_DELAY_INLINE_DONE) != 0 {
            match device.cpu.branch_state.state {
                State::Take => {
                    device.cpu.pc = device.cpu.branch_state.pc;
                    device.cpu.branch_state.state = State::Step;
                }
                State::NotTaken => {
                    device.cpu.pc = block_pc + retired as u64 * 4;
                    device.cpu.branch_state.state = State::Step;
                }
                _ => unreachable!("inline delay slot only follows Take or NotTaken"),
            }
        } else {
            match device.cpu.branch_state.state {
                State::Step => {
                    if (raw_ret & FLAG_SAVESTATE_LOADED) != 0 {
                        device.cpu.pc += 4;
                    } else {
                        device.cpu.pc = block_pc + retired as u64 * 4;
                    }
                }
                State::Take => {
                    device.cpu.pc += 4;
                    device.cpu.branch_state.state = State::DelaySlotTaken;
                }
                State::NotTaken => {
                    device.cpu.pc += 4;
                    device.cpu.branch_state.state = State::DelaySlotNotTaken;
                }
                State::DelaySlotTaken => {
                    device.cpu.pc = device.cpu.branch_state.pc;
                    device.cpu.branch_state.state = State::Step;
                }
                State::DelaySlotNotTaken => {
                    device.cpu.pc += 4;
                    device.cpu.branch_state.state = State::Step;
                }
                State::Discard => {
                    device.cpu.pc += 8;
                    device.cpu.branch_state.state = State::Step;
                }
                State::Exception => {
                    device.cpu.branch_state.state = State::Step;
                }
                // Mirrors cpu::run: jr/jalr to a misaligned target faults after the delay slot.
                State::TakeAddressError => {
                    device.cpu.pc += 4;
                    device.cpu.branch_state.state = State::DelaySlotAddressError;
                }
                State::DelaySlotAddressError => {
                    device.cpu.pc = device.cpu.branch_state.pc;
                    device.cpu.branch_state.state = State::Step;
                    device::exceptions::address_error_exception(device, device.cpu.pc);
                }
            }
        }
    }

    if device.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] > device.cpu.next_event_count {
        device::events::trigger_event(device);
        return true;
    }
    false
}

// --- Standalone per-instruction handlers (D-23, D-26; used for uncached KSEG1 & single-opcode fallback) ---

pub fn install(device: &mut device::Device) {
    device.cpu.instrs[9] = addiu;
    device.cpu.instrs[13] = ori;
    device.cpu.special_instrs[0] = sll;
    device.cpu.special_instrs[33] = addu;
    device.cpu.special_instrs[35] = subu;
    device.cpu.special_instrs[36] = and_;
    device.cpu.special_instrs[37] = bit_or;
    device.cpu.special_instrs[38] = xor;
    device.cpu.special_instrs[39] = nor;
}

#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn ori(device: &mut device::Device, opcode: u32) {
    FALLBACK_CALLS.fetch_add(1, Ordering::Relaxed);
    device::cpu_instructions::ori(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn addiu(device: &mut device::Device, opcode: u32) {
    FALLBACK_CALLS.fetch_add(1, Ordering::Relaxed);
    device::cpu_instructions::addiu(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn sll(device: &mut device::Device, opcode: u32) {
    FALLBACK_CALLS.fetch_add(1, Ordering::Relaxed);
    device::cpu_instructions::sll(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn addu(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::addu(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn subu(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::subu(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn and_(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::and(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn bit_or(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::or(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn xor(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::xor(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn nor(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::nor(device, opcode);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
pub(super) type NativeSingle = unsafe extern "system" fn(*mut device::Device, u32);

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
pub(super) fn execute_single(
    device: &mut device::Device,
    opcode: u32,
    handler: Result<NativeSingle, &'static str>,
    fallback: fn(&mut device::Device, u32),
) {
    match handler {
        Ok(handler) => {
            NATIVE_CALLS.fetch_add(1, Ordering::Relaxed);
            // SAFETY: SinglePageCode finalized an RX System-ABI function matching NativeSingle.
            unsafe { handler(std::ptr::from_mut(device), opcode) };
        }
        Err(_) => {
            FALLBACK_CALLS.fetch_add(1, Ordering::Relaxed);
            fallback(device, opcode);
        }
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
pub fn ori(device: &mut device::Device, opcode: u32) {
    if !enabled() {
        return device::cpu_instructions::ori(device, opcode);
    }
    execute_single(device, opcode, native_ori(), device::cpu_instructions::ori);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
pub fn addiu(device: &mut device::Device, opcode: u32) {
    if !enabled() {
        return device::cpu_instructions::addiu(device, opcode);
    }
    execute_single(
        device,
        opcode,
        native_addiu(),
        device::cpu_instructions::addiu,
    );
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
pub fn sll(device: &mut device::Device, opcode: u32) {
    if !enabled() {
        return device::cpu_instructions::sll(device, opcode);
    }
    execute_single(device, opcode, native_sll(), device::cpu_instructions::sll);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[derive(Clone, Copy)]
enum RAlu {
    Addu,
    Subu,
    And,
    Or,
    Xor,
    Nor,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
macro_rules! native_r_handler {
    ($name:ident, $mode:ident, $fallback:path) => {
        pub fn $name(device: &mut device::Device, opcode: u32) {
            if !enabled() {
                return $fallback(device, opcode);
            }
            execute_single(device, opcode, native_r_alu(RAlu::$mode), $fallback);
        }
    };
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(addu, Addu, device::cpu_instructions::addu);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(subu, Subu, device::cpu_instructions::subu);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(and_, And, device::cpu_instructions::and);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(bit_or, Or, device::cpu_instructions::or);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(xor, Xor, device::cpu_instructions::xor);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(nor, Nor, device::cpu_instructions::nor);

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
static ORI_CODE: std::sync::OnceLock<Result<SinglePageCode<NativeSingle>, String>> =
    std::sync::OnceLock::new();
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
static ADDIU_CODE: std::sync::OnceLock<Result<SinglePageCode<NativeSingle>, String>> =
    std::sync::OnceLock::new();
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
static SLL_CODE: std::sync::OnceLock<Result<SinglePageCode<NativeSingle>, String>> =
    std::sync::OnceLock::new();
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
static R_ALU_CODES: [std::sync::OnceLock<Result<SinglePageCode<NativeSingle>, String>>; 6] =
    [const { std::sync::OnceLock::new() }; 6];

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn native_ori() -> Result<NativeSingle, &'static str> {
    ORI_CODE
        .get_or_init(|| SinglePageCode::new(&emit_ori()))
        .as_ref()
        .map(|c| c.handler)
        .map_err(|_| "native ori unavailable")
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn native_addiu() -> Result<NativeSingle, &'static str> {
    ADDIU_CODE
        .get_or_init(|| SinglePageCode::new(&emit_addiu()))
        .as_ref()
        .map(|c| c.handler)
        .map_err(|_| "native addiu unavailable")
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn native_sll() -> Result<NativeSingle, &'static str> {
    SLL_CODE
        .get_or_init(|| SinglePageCode::new(&emit_sll()))
        .as_ref()
        .map(|c| c.handler)
        .map_err(|_| "native sll unavailable")
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn native_r_alu(mode: RAlu) -> Result<NativeSingle, &'static str> {
    let slot = match mode {
        RAlu::Addu => 0,
        RAlu::Subu => 1,
        RAlu::And => 2,
        RAlu::Or => 3,
        RAlu::Xor => 4,
        RAlu::Nor => 5,
    };
    R_ALU_CODES[slot]
        .get_or_init(|| SinglePageCode::new(&emit_r_alu(mode)))
        .as_ref()
        .map(|c| c.handler)
        .map_err(|_| "native R-ALU unavailable")
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_r_alu(mode: RAlu) -> Vec<u8> {
    let gpr_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, gpr);
    let displacement = i32::try_from(gpr_offset).expect("Device gpr offset must fit disp32");

    let mut code = vec![
        0x49, 0x89, 0xCA, // mov r10, rcx
        0x44, 0x8B, 0xDA, // mov r11d, edx
        0x41, 0x8B, 0xC3, // mov eax, r11d
        0xC1, 0xE8, 0x15, // shr eax, 21 (rs)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x49, 0x89, 0xC0, // mov r8, rax
        0x4D, 0x01, 0xD0, // add r8, r10
        0x4D, 0x8B, 0x88, // mov r9, [r8 + gpr_offset]
    ];
    code.extend_from_slice(&displacement.to_le_bytes());
    code.extend_from_slice(&[
        0x41, 0x8B, 0xC3, // mov eax, r11d
        0xC1, 0xE8, 0x10, // shr eax, 16 (rt)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x49, 0x89, 0xC0, // mov r8, rax
        0x4D, 0x01, 0xD0, // add r8, r10
        0x49, 0x8B, 0x80, // mov rax, [r8 + gpr_offset]
    ]);
    code.extend_from_slice(&displacement.to_le_bytes());
    match mode {
        RAlu::Addu => code.extend_from_slice(&[0x41, 0x01, 0xC1, 0x4D, 0x63, 0xC9]),
        RAlu::Subu => code.extend_from_slice(&[0x41, 0x29, 0xC1, 0x4D, 0x63, 0xC9]),
        RAlu::And => code.extend_from_slice(&[0x49, 0x21, 0xC1]),
        RAlu::Or => code.extend_from_slice(&[0x49, 0x09, 0xC1]),
        RAlu::Xor => code.extend_from_slice(&[0x49, 0x31, 0xC1]),
        RAlu::Nor => code.extend_from_slice(&[0x49, 0x09, 0xC1, 0x49, 0xF7, 0xD1]),
    }
    code.extend_from_slice(&[
        0x41, 0x8B, 0xC3, // mov eax, r11d
        0xC1, 0xE8, 0x0B, // shr eax, 11 (rd)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x49, 0x03, 0xC2, // add rax, r10
        0x4C, 0x89, 0x88, // mov [rax + gpr_offset], r9
    ]);
    code.extend_from_slice(&displacement.to_le_bytes());
    code.push(0xC3);
    code
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_sll() -> Vec<u8> {
    let gpr_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, gpr);
    let displacement = i32::try_from(gpr_offset).expect("Device gpr offset must fit disp32");

    let mut code = vec![
        0x49, 0x89, 0xCA, // mov r10, rcx (Device*)
        0x44, 0x8B, 0xDA, // mov r11d, edx (opcode)
        0x41, 0x8B, 0xC3, // mov eax, r11d
        0xC1, 0xE8, 0x10, // shr eax, 16 (rt)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x49, 0x89, 0xC0, // mov r8, rax
        0x4D, 0x01, 0xD0, // add r8, r10
        0x45, 0x8B, 0x88, // mov r9d, [r8 + gpr_offset]
    ];
    code.extend_from_slice(&displacement.to_le_bytes());
    code.extend_from_slice(&[
        0x41, 0x8B, 0xCB, // mov ecx, r11d
        0xC1, 0xE9, 0x06, // shr ecx, 6 (sa)
        0x83, 0xE1, 0x1F, // and ecx, 31
        0x41, 0xD3, 0xE1, // shl r9d, cl
        0x4D, 0x63, 0xC9, // movsxd r9, r9d
        0x41, 0x8B, 0xC3, // mov eax, r11d
        0xC1, 0xE8, 0x0B, // shr eax, 11 (rd)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x49, 0x03, 0xC2, // add rax, r10
        0x4C, 0x89, 0x88, // mov [rax + gpr_offset], r9
    ]);
    code.extend_from_slice(&displacement.to_le_bytes());
    code.push(0xC3);
    code
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_addiu() -> Vec<u8> {
    let gpr_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, gpr);
    let displacement = i32::try_from(gpr_offset).expect("Device gpr offset must fit disp32");

    let mut code = vec![
        0x8B, 0xC2, // mov eax, edx
        0xC1, 0xE8, 0x15, // shr eax, 21 (rs)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x48, 0x03, 0xC1, // add rax, rcx
        0x4C, 0x63, 0x88, // movsxd r9, dword ptr [rax + gpr_offset]
    ];
    code.extend_from_slice(&displacement.to_le_bytes());
    code.extend_from_slice(&[
        0x8B, 0xC2, // mov eax, edx
        0x0F, 0xBF, 0xC0, // movsx eax, ax (sign-extended 16-bit immediate)
        0x48, 0x63, 0xC0, // movsxd rax, eax
        0x49, 0x01, 0xC1, // add r9, rax
        0x4D, 0x63, 0xC9, // movsxd r9, r9d (upstream addiu: se32 of the 32-bit sum)
        0x8B, 0xC2, // mov eax, edx
        0xC1, 0xE8, 0x10, // shr eax, 16
        0x83, 0xE0, 0x1F, // and eax, 31 (rt)
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x48, 0x03, 0xC1, // add rax, rcx
        0x4C, 0x89, 0x88, // mov [rax + gpr_offset], r9
    ]);
    code.extend_from_slice(&displacement.to_le_bytes());
    code.push(0xC3);
    code
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_ori() -> Vec<u8> {
    let gpr_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, gpr);
    let displacement = i32::try_from(gpr_offset).expect("Device gpr offset must fit disp32");

    let mut code = vec![
        0x8B, 0xC2, // mov eax, edx
        0xC1, 0xE8, 0x15, // shr eax, 21 (rs)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x48, 0x03, 0xC1, // add rax, rcx
        0x4C, 0x8B, 0x88, // mov r9, [rax + gpr_offset]
    ];
    code.extend_from_slice(&displacement.to_le_bytes());
    code.extend_from_slice(&[
        0x8B, 0xC2, // mov eax, edx
        0x25, 0xFF, 0xFF, 0x00, 0x00, // and eax, 0xffff (imm)
        0x49, 0x09, 0xC1, // or r9, rax
        0x8B, 0xC2, // mov eax, edx
        0xC1, 0xE8, 0x10, // shr eax, 16
        0x83, 0xE0, 0x1F, // and eax, 31 (rt)
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x48, 0x03, 0xC1, // add rax, rcx
        0x4C, 0x89, 0x88, // mov [rax + gpr_offset], r9
    ]);
    code.extend_from_slice(&displacement.to_le_bytes());
    code.push(0xC3);
    code
}
