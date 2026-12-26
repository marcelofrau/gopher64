// UWP-PORT: high-resolution sleep replacing spin_sleep on UWP.
//
// spin_sleep imports timeBeginPeriod/timeEndPeriod/timeGetDevCaps from winmm, which is not
// part of the UWP API partition (docs/xbox-port/05 §4). This mirrors spin_sleep's behaviour
// with a high-resolution waitable timer for the bulk of the wait and a short spin tail for
// accuracy. The Win32 calls used (CreateWaitableTimerExW, SetWaitableTimer,
// WaitForSingleObject, CloseHandle) are all in the UWP partition. (D-14)

use std::ffi::c_void;
use std::time::{Duration, Instant};

// Keep phase across short overruns. After a missed field, avoid a burst of catch-up frames.
fn next_field(deadline: Instant, now: Instant, interval: Duration) -> Instant {
    let next = deadline + interval;
    if next <= now { now + interval } else { next }
}

#[cfg(target_vendor = "uwp")]
pub fn pace_field(limiter: &mut crate::ui::SpeedLimiter, seconds: f64) {
    limiter.limit_freq = 1;
    let interval = Duration::from_secs_f64(seconds);
    let now = Instant::now();
    let deadline = limiter.next_pace_deadline.unwrap_or(now);
    if now < deadline {
        precise_sleep(deadline - now);
        super::diag::record_pace_wall_ns(now.elapsed());
    }
    limiter.next_pace_deadline = Some(next_field(deadline, Instant::now(), interval));
}

type Handle = *mut c_void;

// CREATE_WAITABLE_TIMER_HIGH_RESOLUTION | TIMER_ALL_ACCESS
const CREATE_WAITABLE_TIMER_HIGH_RESOLUTION: u32 = 0x0000_0002;
const TIMER_ALL_ACCESS: u32 = 0x001F_0003;
const INFINITE: u32 = 0xFFFF_FFFF;

unsafe extern "system" {
    fn CreateWaitableTimerExW(
        timer_attributes: *const c_void,
        name: *const u16,
        flags: u32,
        desired_access: u32,
    ) -> Handle;
    fn SetWaitableTimer(
        timer: Handle,
        due_time: *const i64,
        period: i32,
        completion_routine: *const c_void,
        completion_arg: *const c_void,
        resume: i32,
    ) -> i32;
    fn WaitForSingleObject(handle: Handle, milliseconds: u32) -> u32;
    fn CloseHandle(handle: Handle) -> i32;
}

struct CachedTimer(Handle);

impl Drop for CachedTimer {
    fn drop(&mut self) {
        if !self.0.is_null() {
            unsafe {
                CloseHandle(self.0);
            }
        }
    }
}

thread_local! {
    static WAIT_TIMER: CachedTimer = CachedTimer(unsafe {
        CreateWaitableTimerExW(
            std::ptr::null(),
            std::ptr::null(),
            CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
            TIMER_ALL_ACCESS,
        )
    });
}

/// Sleep for approximately `dur`, with sub-millisecond accuracy. Spins the last ~1.8 ms.
pub fn precise_sleep(dur: std::time::Duration) {
    let start = std::time::Instant::now();

    // Leave a short spin tail so Xbox wake-up jitter does not overshoot the deadline.
    const SPIN_TAIL: std::time::Duration = std::time::Duration::from_micros(1800);
    if dur > SPIN_TAIL {
        let wait = dur - SPIN_TAIL;
        if !wait.is_zero() {
            wait_on_timer(wait);
        }
    }

    // Spin until the deadline.
    while start.elapsed() < dur {
        std::hint::spin_loop();
    }
}

fn wait_on_timer(dur: std::time::Duration) {
    let waited = WAIT_TIMER.with(|timer| {
        if timer.0.is_null() {
            return false;
        }
        // Negative due time = relative, in 100-ns units.
        let due: i64 = -((dur.as_nanos() / 100) as i64);
        unsafe {
            if SetWaitableTimer(timer.0, &due, 0, std::ptr::null(), std::ptr::null(), 0) != 0 {
                WaitForSingleObject(timer.0, INFINITE);
                true
            } else {
                false
            }
        }
    });
    if !waited {
        std::thread::sleep(dur);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn field_deadlines() {
        let start = Instant::now();
        let interval = Duration::from_micros(16720);
        assert_eq!(next_field(start, start + Duration::from_millis(2), interval), start + interval);
        let late = start + Duration::from_secs(1);
        assert_eq!(next_field(start, late, interval), late + interval);
        for stride in [3, 1] {
            let mut deadline = start + interval * stride;
            let mut now = start;
            let mut slow = 0;
            for i in 1..=120 {
                let before = now;
                now += Duration::from_micros(14720);
                if i % stride == 0 {
                    now = now.max(deadline);
                    deadline = next_field(deadline, now, interval * stride);
                }
                slow += u32::from(now - before > Duration::from_millis(20));
            }
            assert_eq!(now - start, interval * 120);
            assert_eq!(slow, if stride == 3 { 40 } else { 0 });
            println!("stride={stride} over20={slow}/120 elapsed={:?}", now - start);
        }
    }
}
