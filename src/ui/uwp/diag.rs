// UWP-PORT: diagnostics counters shared with the native host heartbeat (D-07).
use std::sync::atomic::{AtomicU64, Ordering};

static VI_PULSES: AtomicU64 = AtomicU64::new(0);

/// Called once per vertical interrupt. Read by the C++ heartbeat (g64_diag.cpp).
pub fn note_vi_pulse() {
    VI_PULSES.fetch_add(1, Ordering::Relaxed);
}

/// C ABI read of the VI counter for the heartbeat's vi/s report.
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_vi_pulses() -> u64 {
    VI_PULSES.load(Ordering::Relaxed)
}
