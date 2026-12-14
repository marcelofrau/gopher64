// UWP-PORT: diagnostics counters & L1D-resident RDRAM dirty-page bitset shared with native (D-07).
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};

static VI_PULSES: AtomicU64 = AtomicU64::new(0);
static RSP_WALL_NS: AtomicU64 = AtomicU64::new(0);
static RSP_CALLS: AtomicU64 = AtomicU64::new(0);
static PACE_WALL_NS: AtomicU64 = AtomicU64::new(0);
static PACE_CALLS: AtomicU64 = AtomicU64::new(0);

// Sample 1-in-64 RSP calls on CPU-bound titles (Cruis'n USA runs ~6,200 RSP sync points/frame):
// eliminates 98.4% of QueryPerformanceCounter + lock-xadd overhead while keeping /perf rsp_ms accurate.
const RSP_SAMPLE_SHIFT: u32 = 6;
const RSP_SAMPLE_MASK: u64 = (1 << RSP_SAMPLE_SHIFT) - 1;

pub struct RspTimingScope {
    started: Option<std::time::Instant>,
}

impl Drop for RspTimingScope {
    #[inline]
    fn drop(&mut self) {
        if let Some(started) = self.started {
            let scaled_ns = started
                .elapsed()
                .as_nanos()
                .saturating_mul(1u128 << RSP_SAMPLE_SHIFT)
                .min(u128::from(u64::MAX)) as u64;
            RSP_WALL_NS.fetch_add(scaled_ns, Ordering::Relaxed);
        }
    }
}

#[inline]
pub fn begin_rsp_scope() -> RspTimingScope {
    let call_idx = RSP_CALLS.fetch_add(1, Ordering::Relaxed);
    RspTimingScope {
        started: ((call_idx & RSP_SAMPLE_MASK) == 0).then(std::time::Instant::now),
    }
}

#[inline]
pub fn record_pace_wall_ns(duration: std::time::Duration) {
    PACE_WALL_NS.fetch_add(
        duration.as_nanos().min(u128::from(u64::MAX)) as u64,
        Ordering::Relaxed,
    );
    PACE_CALLS.fetch_add(1, Ordering::Relaxed);
}

#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_reset_timing() {
    super::dynarec::jit::reset_counters();
    RSP_WALL_NS.store(0, Ordering::Relaxed);
    RSP_CALLS.store(0, Ordering::Relaxed);
    PACE_WALL_NS.store(0, Ordering::Relaxed);
    PACE_CALLS.store(0, Ordering::Relaxed);
}

#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_rsp_timing() -> u64 {
    RSP_WALL_NS.load(Ordering::Relaxed)
}

#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_rsp_calls() -> u64 {
    RSP_CALLS.load(Ordering::Relaxed)
}

#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_pace_timing() -> u64 {
    PACE_WALL_NS.load(Ordering::Relaxed)
}

#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_pace_calls() -> u64 {
    PACE_CALLS.load(Ordering::Relaxed)
}

// 256-byte bitset covering 8 MiB of RDRAM in 4 KiB pages (32 * 64 = 2048 pages).
// Lets Rust's `check_framebuffers` skip the C++ FFI + 128 KiB `std::vector<bool>` scan on clean pages.
#[unsafe(no_mangle)]
pub static G64_UWP_RDRAM_SYNC_ACTIVE: AtomicBool = AtomicBool::new(false);
#[unsafe(no_mangle)]
pub static G64_UWP_RDRAM_DIRTY_PAGES: [AtomicU64; 32] = {
    const ZERO: AtomicU64 = AtomicU64::new(0);
    [ZERO; 32]
};

#[inline(always)]
pub fn rdram_range_may_be_dirty(address: u32, length: u32) -> bool {
    if !G64_UWP_RDRAM_SYNC_ACTIVE.load(Ordering::Relaxed) || length == 0 {
        return false;
    }
    let start_page = (address >> 12) as usize;
    if start_page >= 2048 {
        return false;
    }
    let end_page = (address.saturating_add(length - 1) >> 12).min(2047) as usize;
    let start_word = start_page >> 6;
    let end_word = end_page >> 6;
    if start_word == end_word {
        let count = end_page - start_page + 1;
        let mask = if count >= 64 {
            u64::MAX
        } else {
            ((1u64 << count) - 1) << (start_page & 63)
        };
        return (G64_UWP_RDRAM_DIRTY_PAGES[start_word].load(Ordering::Relaxed) & mask) != 0;
    }
    let first_mask = u64::MAX << (start_page & 63);
    if (G64_UWP_RDRAM_DIRTY_PAGES[start_word].load(Ordering::Relaxed) & first_mask) != 0 {
        return true;
    }
    for word in &G64_UWP_RDRAM_DIRTY_PAGES[(start_word + 1)..end_word] {
        if word.load(Ordering::Relaxed) != 0 {
            return true;
        }
    }
    let last_bits = (end_page & 63) + 1;
    let last_mask = if last_bits >= 64 {
        u64::MAX
    } else {
        (1u64 << last_bits) - 1
    };
    (G64_UWP_RDRAM_DIRTY_PAGES[end_word].load(Ordering::Relaxed) & last_mask) != 0
}

/// Called once per vertical interrupt. Read by the C++ heartbeat (g64_diag.cpp).
pub fn note_vi_pulse() {
    VI_PULSES.fetch_add(1, Ordering::Relaxed);
}

/// C ABI read of the VI counter for the heartbeat's vi/s report.
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_vi_pulses() -> u64 {
    VI_PULSES.load(Ordering::Relaxed)
}
