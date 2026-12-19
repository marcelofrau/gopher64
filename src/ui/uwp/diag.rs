// UWP-PORT: diagnostics counters & L1D-resident RDRAM dirty-page bitset shared with native (D-07).
use std::cell::Cell;
use std::sync::atomic::{AtomicU64, Ordering};

static VI_PULSES: AtomicU64 = AtomicU64::new(0);
static RSP_WALL_NS: AtomicU64 = AtomicU64::new(0);
static RSP_CALLS: AtomicU64 = AtomicU64::new(0);
static PACE_WALL_NS: AtomicU64 = AtomicU64::new(0);
static PACE_CALLS: AtomicU64 = AtomicU64::new(0);

// Sample 1-in-64 RSP calls on CPU-bound titles (Cruis'n USA runs ~6,200 RSP sync points/frame):
// eliminates 98.4% of QueryPerformanceCounter + lock-xadd overhead while keeping /perf rsp_ms accurate.
const RSP_SAMPLE_SHIFT: u32 = 6;
const RSP_SAMPLE_MASK: u64 = (1 << RSP_SAMPLE_SHIFT) - 1;

thread_local! {
    // Only subtract RDP intervals from the exact burst that was sampled.
    static NESTED_RDP_NS: Cell<Option<u64>> = const { Cell::new(None) };
    static FRAME_RSP_NS: Cell<u64> = const { Cell::new(0) };
    static FRAME_RSP_CALLS: Cell<u64> = const { Cell::new(0) };
    static FRAME_PACE_NS: Cell<u64> = const { Cell::new(0) };
}

#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_record_nested_rdp(ns: u64) -> bool {
    let Some(previous) = NESTED_RDP_NS.get() else { return false };
    NESTED_RDP_NS.set(Some(previous.saturating_add(ns)));
    true
}

#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_take_frame_timing(out: *mut u64) {
    let values = [FRAME_RSP_NS.take(), FRAME_RSP_CALLS.take(), FRAME_PACE_NS.take()];
    // SAFETY: the emulator-thread heartbeat supplies three writable u64s.
    unsafe { std::ptr::copy_nonoverlapping(values.as_ptr(), out, values.len()) };
}

pub struct RspTimingScope {
    started: Option<std::time::Instant>,
}

impl Drop for RspTimingScope {
    #[inline]
    fn drop(&mut self) {
        let nested = NESTED_RDP_NS.take().unwrap_or_default();
        if let Some(started) = self.started {
            let ns = started.elapsed().as_nanos().min(u128::from(u64::MAX >> RSP_SAMPLE_SHIFT)) as u64;
            RSP_WALL_NS.fetch_add(ns << RSP_SAMPLE_SHIFT, Ordering::Relaxed);
            let exclusive = ns.saturating_sub(nested) << RSP_SAMPLE_SHIFT;
            FRAME_RSP_NS.set(FRAME_RSP_NS.get().saturating_add(exclusive));
        }
    }
}

#[inline]
pub fn begin_rsp_scope() -> RspTimingScope {
    let call_idx = RSP_CALLS.fetch_add(1, Ordering::Relaxed);
    FRAME_RSP_CALLS.set(FRAME_RSP_CALLS.get() + 1);
    NESTED_RDP_NS.set(Some(0));
    RspTimingScope {
        started: ((call_idx & RSP_SAMPLE_MASK) == 0).then(std::time::Instant::now),
    }
}

#[inline]
pub fn record_pace_wall_ns(duration: std::time::Duration) {
    FRAME_PACE_NS.set(FRAME_PACE_NS.get() + duration.as_nanos() as u64);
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
    for i in 0..EVENT_TYPES {
        EVENT_WALL_NS[i].store(0, Ordering::Relaxed);
        EVENT_CALLS[i].store(0, Ordering::Relaxed);
    }
}

// Per-event-type wall time, sampled 1-in-16 like the RSP scope. Nested RSP time
// (SP events) is included, so subtract rsp_ms when reading the SP slot.
const EVENT_TYPES: usize = crate::device::events::EVENT_TYPE_COUNT;
const EVENT_SAMPLE_SHIFT: u32 = 4;
static EVENT_WALL_NS: [AtomicU64; EVENT_TYPES] = [const { AtomicU64::new(0) }; EVENT_TYPES];
static EVENT_CALLS: [AtomicU64; EVENT_TYPES] = [const { AtomicU64::new(0) }; EVENT_TYPES];

pub struct EventTimingScope {
    kind: usize,
    started: Option<std::time::Instant>,
}

impl Drop for EventTimingScope {
    #[inline]
    fn drop(&mut self) {
        if let Some(started) = self.started {
            let scaled_ns = (started.elapsed().as_nanos() << EVENT_SAMPLE_SHIFT).min(u128::from(u64::MAX)) as u64;
            EVENT_WALL_NS[self.kind].fetch_add(scaled_ns, Ordering::Relaxed);
        }
    }
}

#[inline]
pub fn begin_event_scope(kind: usize) -> EventTimingScope {
    let kind = kind.min(EVENT_TYPES - 1);
    let call_idx = EVENT_CALLS[kind].fetch_add(1, Ordering::Relaxed);
    EventTimingScope {
        kind,
        started: ((call_idx & ((1 << EVENT_SAMPLE_SHIFT) - 1)) == 0).then(std::time::Instant::now),
    }
}

/// Fills `ns`/`calls` (EVENT_TYPE_COUNT entries each); returns the entry count.
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_event_timing(ns: *mut u64, calls: *mut u64, cap: usize) -> usize {
    let n = cap.min(EVENT_TYPES);
    if ns.is_null() || calls.is_null() {
        return 0;
    }
    for i in 0..n {
        // SAFETY: caller provides `cap` writable entries in both arrays.
        unsafe {
            *ns.add(i) = EVENT_WALL_NS[i].load(Ordering::Relaxed);
            *calls.add(i) = EVENT_CALLS[i].load(Ordering::Relaxed);
        }
    }
    n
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

/// Called once per vertical interrupt. Read by the C++ heartbeat (g64_diag.cpp).
pub fn note_vi_pulse() {
    VI_PULSES.fetch_add(1, Ordering::Relaxed);
}

/// C ABI read of the VI counter for the heartbeat's vi/s report.
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_vi_pulses() -> u64 {
    VI_PULSES.load(Ordering::Relaxed)
}
