// UWP-PORT: in-RAM suspend/resume snapshot so returning to the UWP menu does not lose
// the running game state, without modifying user savestate slots 0-9. (D-14)

use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, Ordering};

use crate::{device, retroachievements, savestates, ui};

static RESUME_STATE: Mutex<Option<savestates::SavestateData>> = Mutex::new(None);
static RESUME_REQUESTED: AtomicBool = AtomicBool::new(false);

pub fn has_snapshot() -> bool {
    RESUME_STATE
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .is_some()
}

pub fn request_resume() -> bool {
    let available = has_snapshot();
    RESUME_REQUESTED.store(available, Ordering::Release);
    available
}

pub fn clear() {
    RESUME_REQUESTED.store(false, Ordering::Release);
    *RESUME_STATE.lock().unwrap_or_else(|e| e.into_inner()) = None;
}

pub fn capture(device: &mut device::Device) {
    if device.vi.elapsed_time <= 0.0
        || device.netplay.is_some()
        || retroachievements::get_hardcore()
    {
        clear();
        return;
    }
    let snapshot = savestates::capture_in_memory(device);
    *RESUME_STATE.lock().unwrap_or_else(|e| e.into_inner()) = Some(snapshot);
    RESUME_REQUESTED.store(false, Ordering::Release);
    super::entry::log("resume: captured in-RAM game snapshot");
}

pub fn maybe_restore(device: &mut device::Device) {
    if !RESUME_REQUESTED.swap(false, Ordering::AcqRel) {
        return;
    }
    let snapshot = RESUME_STATE
        .lock()
        .unwrap_or_else(|e| e.into_inner())
        .take();
    let Some(snapshot) = snapshot else {
        return;
    };
    // Highest key so load_savestate(rewind, None) pops this snapshot.
    device
        .ui
        .savestate
        .rewind_pool
        .insert(i32::MAX, snapshot);
    savestates::load_savestate(device, true, None);
    device.cpu.running = true;
    ui::video::onscreen_message("Game resumed", ui::video::MESSAGE_LENGTH_MESSAGE_VERY_SHORT);
    super::entry::log("resume: restored in-RAM game snapshot");
}
