// UWP-PORT: flat 4 KiB-page mirror of cop0.tlb_lut_r/tlb_lut_w for the x86_64 dynarec (D-30).
// One u32 per virtual page (1M pages, read table then write table): `(phys_page & 0x1FFF_F000) | 1`
// for a cached, mapped page, 0 otherwise (uncached/unmapped pages always take the slow path).
// Same idea as Mupen64Plus' memory_map/tlb_LUT (GPL-2.0-or-later); written from scratch.
use crate::device;
use std::sync::atomic::{AtomicU64, Ordering};

pub const PAGES: usize = 1 << 20;

pub static TLB_WRITES: AtomicU64 = AtomicU64::new(0);
pub static REBUILDS: AtomicU64 = AtomicU64::new(0);
static SLOW_LOADS: AtomicU64 = AtomicU64::new(0);
static SLOW_STORES: AtomicU64 = AtomicU64::new(0);
static SLOW_EXCEPTIONS: AtomicU64 = AtomicU64::new(0);
static TLB_EXCEPTIONS: AtomicU64 = AtomicU64::new(0);

/// Counts a JIT load/store that left native code, and whether it raised a (TLB) exception.
pub fn count_slow_mem(device: &device::Device, store: bool) {
    if store {
        SLOW_STORES.fetch_add(1, Ordering::Relaxed);
    } else {
        SLOW_LOADS.fetch_add(1, Ordering::Relaxed);
    }
    if device.cpu.branch_state.state == device::cpu::State::Exception {
        SLOW_EXCEPTIONS.fetch_add(1, Ordering::Relaxed);
        // Cause.ExcCode 1..=3: TLB modification / TLB load miss / TLB store miss.
        let code = (device.cpu.cop0.regs[device::cop0::COP0_CAUSE_REG] >> 2) & 0x1F;
        if (1..=3).contains(&code) {
            TLB_EXCEPTIONS.fetch_add(1, Ordering::Relaxed);
        }
    }
}

/// [tlb_writes, flat_rebuilds, slow_loads, slow_stores, slow_exceptions, tlb_exceptions,
/// superloop_tsc, native_tsc, chain_entries, line_fills] (cumulative).
#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_cpu_jit_counters(out: *mut u64) {
    let [superloop, native, entries, fills] = super::jit::time_counters();
    let v = [
        TLB_WRITES.load(Ordering::Relaxed),
        REBUILDS.load(Ordering::Relaxed),
        SLOW_LOADS.load(Ordering::Relaxed),
        SLOW_STORES.load(Ordering::Relaxed),
        SLOW_EXCEPTIONS.load(Ordering::Relaxed),
        TLB_EXCEPTIONS.load(Ordering::Relaxed),
        superloop,
        native,
        entries,
        fills,
    ];
    // SAFETY: caller passes a buffer of at least 10 u64.
    unsafe { std::ptr::copy_nonoverlapping(v.as_ptr(), out, v.len()) };
}

#[derive(Default)]
pub struct TlbFlat {
    /// Address of `table[0]` once built, 0 while unbuilt (read by emitted code).
    pub base: usize,
    table: Vec<u32>,
}

// A cloned/restored device starts unbuilt and is rebuilt from the authoritative maps on first use.
impl Clone for TlbFlat {
    fn clone(&self) -> Self {
        Self::default()
    }
}

fn encode(lut: Option<&device::tlb::TlbLut>) -> u32 {
    match lut {
        Some(l) if l.cached => ((l.address & 0x1FFF_F000) as u32) | 1,
        _ => 0,
    }
}

pub fn ensure_built(device: &mut device::Device) {
    let cop0 = &mut device.cpu.cop0;
    if cop0.tlb_flat.base != 0 {
        return;
    }
    let mut table = vec![0u32; PAGES * 2];
    for (&page, lut) in &cop0.tlb_lut_r {
        table[page as usize & (PAGES - 1)] = encode(Some(lut));
    }
    for (&page, lut) in &cop0.tlb_lut_w {
        table[PAGES + (page as usize & (PAGES - 1))] = encode(Some(lut));
    }
    cop0.tlb_flat.base = table.as_ptr() as usize;
    cop0.tlb_flat.table = table;
    REBUILDS.fetch_add(1, Ordering::Relaxed);
}

/// Re-reads every page covered by TLB entry `index` from the maps (called after tlb_map/tlb_unmap).
pub fn sync_entry(device: &mut device::Device, index: u64) {
    TLB_WRITES.fetch_add(1, Ordering::Relaxed);
    let cop0 = &mut device.cpu.cop0;
    if cop0.tlb_flat.base == 0 {
        return;
    }
    let e = cop0.tlb_entries[index as usize];
    for (start, end) in [(e.start_even, e.end_even), (e.start_odd, e.end_odd)] {
        let mut i = start;
        while i < end {
            let page = i >> 12;
            let slot = page as usize & (PAGES - 1);
            cop0.tlb_flat.table[slot] = encode(cop0.tlb_lut_r.get(&page));
            cop0.tlb_flat.table[PAGES + slot] = encode(cop0.tlb_lut_w.get(&page));
            i += 0x1000;
        }
    }
}

/// Changes whenever a virtual page may map elsewhere (TLB write, or a cloned/restored device).
#[inline]
pub fn generation() -> u64 {
    TLB_WRITES.load(Ordering::Relaxed) + REBUILDS.load(Ordering::Relaxed)
}

/// Physical address for a cached mapped read of `vaddr`, if the page is in the table.
#[inline]
pub fn lookup_read(device: &device::Device, vaddr: u64) -> Option<u64> {
    let t = &device.cpu.cop0.tlb_flat.table;
    let e = *t.get(((vaddr & 0xFFFF_FFFF) >> 12) as usize)?;
    (e != 0).then(|| u64::from(e & 0x1FFF_F000) | (vaddr & 0xFFF))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn lut(address: u64, cached: bool) -> device::tlb::TlbLut {
        device::tlb::TlbLut { address, cached }
    }

    #[test]
    fn encode_masks_cached_pages_and_rejects_the_rest() {
        assert_eq!(encode(None), 0);
        assert_eq!(encode(Some(&lut(0x1234_5000, false))), 0);
        assert_eq!(encode(Some(&lut(0x0012_3000, true))), 0x0012_3001);
        // Bits outside 0x1FFF_F000 are dropped; the low bit marks the entry as present.
        assert_eq!(encode(Some(&lut(0xFFFF_FFFF_FFFF_FFFF, true))), 0x1FFF_F001);
    }

    #[test]
    fn lookup_is_empty_until_built_and_translates_after() {
        let mut dev = device::Device::new(false);
        assert_eq!(lookup_read(&dev, 0x8000_0000), None);
        dev.cpu.cop0.tlb_lut_r.insert(0x1000, lut(0x0020_0000, true));
        dev.cpu.cop0.tlb_lut_r.insert(0x1001, lut(0x0030_0000, false));
        dev.cpu.cop0.tlb_lut_w.insert(0x1000, lut(0x0040_0000, true));
        let before = generation();
        ensure_built(&mut dev);
        assert_ne!(dev.cpu.cop0.tlb_flat.base, 0);
        assert!(generation() > before);
        assert_eq!(lookup_read(&dev, 0x0100_0ABC), Some(0x0020_0ABC));
        // Uncached and unmapped pages take the slow path.
        assert_eq!(lookup_read(&dev, 0x0100_1000), None);
        assert_eq!(lookup_read(&dev, 0x0200_0000), None);
        // The write table is stored after the read table.
        assert_eq!(dev.cpu.cop0.tlb_flat.table[PAGES + 0x1000], 0x0040_0001);
        // A second call keeps the table.
        let base = dev.cpu.cop0.tlb_flat.base;
        ensure_built(&mut dev);
        assert_eq!(dev.cpu.cop0.tlb_flat.base, base);
    }

    #[test]
    fn clone_starts_unbuilt() {
        let mut dev = device::Device::new(false);
        ensure_built(&mut dev);
        let copy = dev.cpu.cop0.tlb_flat.clone();
        assert_eq!(copy.base, 0);
        assert!(copy.table.is_empty());
    }

    #[test]
    fn sync_entry_before_build_only_counts_the_write() {
        let mut dev = device::Device::new(false);
        let before = TLB_WRITES.load(Ordering::Relaxed);
        sync_entry(&mut dev, 0);
        assert!(TLB_WRITES.load(Ordering::Relaxed) > before);
        assert_eq!(dev.cpu.cop0.tlb_flat.base, 0);
    }
}
