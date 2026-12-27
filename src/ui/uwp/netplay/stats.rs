// UWP-PORT: what netplay costs and how the connection behaves, for the live probe. (D-46)

use std::sync::Mutex;
use std::time::Duration;

#[derive(Clone, Copy, Default, serde::Serialize)]
struct Cost {
    count: u64,
    total_us: u64,
    max_us: u64,
}

impl Cost {
    fn add(&mut self, time: Duration) {
        let time = time.as_micros() as u64;
        self.count += 1;
        self.total_us += time;
        self.max_us = self.max_us.max(time);
    }
}

#[derive(Clone, Copy, Default, serde::Serialize)]
pub struct Stats {
    pub connected: bool,
    pub disconnected: bool,
    frames: u64,
    replayed_frames: u64,
    /// Longest run of frames that had to be simulated again.
    longest_replay: u64,
    #[serde(skip)]
    replay: u64,
    saves: Cost,
    loads: Cost,
    /// Fields where the game had to wait because the other side was too far behind.
    waits: u64,
    desyncs: u64,
    interruptions: u64,
    ping_ms: u32,
    frames_ahead: i32,
    input_delay: usize,
    /// Frames with a button or stick held, per player. Every side must see about the same.
    active_inputs: [u64; 4],
}

static STATS: Mutex<Option<Stats>> = Mutex::new(None);

fn with(update: impl FnOnce(&mut Stats)) {
    if let Some(stats) = STATS.lock().unwrap_or_else(|e| e.into_inner()).as_mut() {
        update(stats);
    }
}

pub fn begin() {
    *STATS.lock().unwrap_or_else(|e| e.into_inner()) = Some(Stats::default());
}

pub fn get() -> Option<Stats> {
    *STATS.lock().unwrap_or_else(|e| e.into_inner())
}

pub fn saved(time: Duration) {
    with(|stats| stats.saves.add(time));
}

pub fn loaded(time: Duration) {
    with(|stats| stats.loads.add(time));
}

pub fn waited() {
    with(|stats| stats.waits += 1);
}

pub fn event(event: &ggrs::GgrsEvent<crate::netplay::GgrsConfig>) {
    match event {
        ggrs::GgrsEvent::DesyncDetected { frame, .. } => {
            super::super::entry::log(&format!("netplay: desync at frame {frame}"));
            with(|stats| stats.desyncs += 1);
        }
        ggrs::GgrsEvent::NetworkInterrupted { .. } => {
            super::super::entry::log("netplay: connection interrupted");
            with(|stats| stats.interruptions += 1);
        }
        ggrs::GgrsEvent::Disconnected { .. } => {
            super::super::entry::log("netplay: a player disconnected");
        }
        _ => {}
    }
}

pub fn advanced(replaying: bool, inputs: &[(crate::ui::input::InputData, ggrs::InputStatus)]) {
    with(|stats| {
        stats.frames += 1;
        if !replaying {
            for (count, (input, _)) in stats.active_inputs.iter_mut().zip(inputs) {
                *count += u64::from(input.data != 0);
            }
        }
        if replaying {
            stats.replayed_frames += 1;
            stats.replay += 1;
            stats.longest_replay = stats.longest_replay.max(stats.replay);
        } else {
            stats.replay = 0;
        }
    });
}

/// Once per field.
pub fn session(netplay: &crate::netplay::Netplay) {
    let session = &netplay.session;
    with(|stats| {
        stats.connected = true;
        stats.disconnected |= netplay.disconnected;
        stats.input_delay = netplay.input_delay;
        stats.frames_ahead = session.frames_ahead();
        if stats.frames.is_multiple_of(60) {
            stats.ping_ms = session
                .remote_player_handles()
                .into_iter()
                .filter_map(|handle| session.network_stats(handle).ok())
                .map(|network| network.ping as u32)
                .max()
                .unwrap_or(0);
        }
    });
}
