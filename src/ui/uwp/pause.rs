// UWP-PORT: in-game pause menu. The emulator thread stops at the VI boundary and keeps presenting
// the last frame with the menu drawn by uwp/shell/pause_menu.cpp. (D-45)

use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

use crate::{cheats, device, retroachievements, ui};

static REQUESTED: AtomicBool = AtomicBool::new(false);
static RESTART: AtomicBool = AtomicBool::new(false);
static HARDCORE_TAP: Mutex<Option<Instant>> = Mutex::new(None);
static GAME_CRC: Mutex<Option<String>> = Mutex::new(None);

// Keep these in step with uwp/shell/pause_menu.h.
const UP: u32 = 1 << 0;
const DOWN: u32 = 1 << 1;
const LEFT: u32 = 1 << 2;
const RIGHT: u32 = 1 << 3;
const ACCEPT: u32 = 1 << 4;
const BACK: u32 = 1 << 5;
const CLOSE: u32 = 1 << 6;

const ACTION_NONE: i32 = 0;
const ACTION_SAVE: i32 = 2;
const ACTION_LOAD: i32 = 3;
const ACTION_RESET: i32 = 4;
const ACTION_EXIT: i32 = 5;
const ACTION_RESTART: i32 = 6;
const ACTION_CHANGED: i32 = 7;

#[repr(C)]
struct PauseState {
    saved_at: [i64; 10],
    slot: i32,
    // upscale, filter, CRT, SSAA, integer scaling, widescreen, VSync, show FPS
    settings: [i32; 8],
}

unsafe extern "C" {
    fn g64_pause_open(state: *const PauseState, title: *const std::ffi::c_char) -> bool;
    fn g64_pause_frame(
        state: *mut PauseState,
        buttons: u32,
        now_ms: u64,
        width: i32,
        height: i32,
    ) -> i32;
    fn g64_pause_close();
    fn g64_pause_add_cheat(
        name: *const std::ffi::c_char,
        note: *const std::ffi::c_char,
        options: *const *const std::ffi::c_char,
        option_count: i32,
        choice: i32,
    );
    fn g64_pause_cheat_choice(index: i32) -> i32;
    // uwp/compat/pause_achievements.c
    fn g64_uwp_pause_list_achievements();
    // parallel-rdp/interface.cpp
    fn g64_uwp_set_live_video(crt: bool, integer_scaling: bool, widescreen: bool, show_fps: bool);
}

pub(crate) fn request() {
    REQUESTED.store(true, Ordering::Relaxed);
}

pub(crate) fn take_request() -> bool {
    REQUESTED.swap(false, Ordering::Relaxed)
}

pub(crate) fn push_exit() {
    push_user_event(3);
}

/// Drops everything left over from the previous game.
pub(crate) fn reset() {
    REQUESTED.store(false, Ordering::Relaxed);
    RESTART.store(false, Ordering::Relaxed);
    *HARDCORE_TAP.lock().unwrap_or_else(|e| e.into_inner()) = None;
    *GAME_CRC.lock().unwrap_or_else(|e| e.into_inner()) = None;
}

/// True once after the menu asked for a new renderer; the host then runs the same ROM again.
pub(crate) fn take_restart() -> bool {
    RESTART.swap(false, Ordering::Relaxed)
}

/// Called once per field, after pending savestates were processed.
pub(crate) fn maybe_run(device: &mut device::Device) {
    if let Some(netplay) = &device.netplay {
        return super::netplay::abi::in_game(netplay);
    }
    if !REQUESTED.swap(false, Ordering::Relaxed)
        || !device.cpu.running
        || device.bk2_playback.is_some()
    {
        return;
    }
    if retroachievements::get_hardcore() {
        // Upstream does not allow pausing in hardcore, and leaving loses unsaved progress.
        let mut last = HARDCORE_TAP.lock().unwrap_or_else(|e| e.into_inner());
        if last.is_some_and(|tap| tap.elapsed() < Duration::from_secs(4)) {
            push_user_event(3);
        } else {
            *last = Some(Instant::now());
            ui::video::onscreen_message(
                "Hardcore mode cannot pause.\nPress {View} again to leave the game. Unsaved progress will be lost.",
                ui::video::MESSAGE_LENGTH_MESSAGE_SHORT,
            );
        }
        return;
    }
    run(device);
}

fn run(device: &mut device::Device) {
    let mut state = PauseState {
        saved_at: std::array::from_fn(|slot| saved_at(&device.ui, slot)),
        slot: device.ui.storage.save_state_slot as i32,
        settings: read_settings(&device.ui.config.video),
    };
    let title = std::ffi::CString::new(std::env::var("G64_GAME_TITLE").unwrap_or_default())
        .unwrap_or_default();
    if !unsafe { g64_pause_open(&state, title.as_ptr()) } {
        return;
    }
    let crc = game_crc(device);
    let cheat_rows = list_cheats(&crc);
    unsafe { g64_uwp_pause_list_achievements() };
    super::entry::log("pause: menu opened");
    let audio = device.ui.audio.audio_stream;
    if !audio.is_null() {
        unsafe { super::audio::SDL_PauseAudioStreamDevice(audio) };
    }

    let started = Instant::now();
    let mut changed = false;
    let action = loop {
        let Some(buttons) = poll(&mut device.ui) else {
            break ACTION_NONE; // the window is closing
        };
        let (mut width, mut height) = (0, 0);
        unsafe {
            sdl3_sys::video::SDL_GetWindowSizeInPixels(
                device.ui.video.window,
                &mut width,
                &mut height,
            )
        };
        let now = started.elapsed().as_millis() as u64;
        match unsafe { g64_pause_frame(&mut state, buttons, now, width, height) } {
            ACTION_NONE => {}
            ACTION_CHANGED => {
                changed = true;
                apply_live(&mut device.ui, &state.settings);
            }
            action => break action,
        }
        present();
    };
    let cheat_changes = changed_cheats(&cheat_rows);
    unsafe { g64_pause_close() };
    if !cheat_changes.is_empty() {
        apply_cheats(device, &crc, cheat_changes);
    }

    if action == ACTION_RESTART {
        let video = &mut device.ui.config.video;
        video.upscale = state.settings[0] as u32;
        video.ssaa = state.settings[3] != 0;
        video.vsync = state.settings[6] != 0;
    }
    if changed && let Err(error) = device.ui.config.save() {
        super::entry::log(&format!("pause: could not save settings: {error}"));
    }

    // Always draws once without the menu, which releases its image. Then waits for the button that
    // closed the menu, so the game does not see it.
    let closing = Instant::now();
    loop {
        present();
        if !poll(&mut device.ui).is_some_and(|buttons| buttons != 0)
            || closing.elapsed() > Duration::from_millis(500)
        {
            break;
        }
    }
    REQUESTED.store(false, Ordering::Relaxed);

    if !audio.is_null() {
        unsafe { super::audio::SDL_ResumeAudioStreamDevice(audio) };
    }
    device.ui.speed_limiter.next_pace_deadline = None;

    // The next field handles these exactly like the hotkeys. The slot is switched first.
    if state.slot != device.ui.storage.save_state_slot as i32 {
        push_slot_key(state.slot);
    }
    match action {
        ACTION_SAVE => push_user_event(1),
        ACTION_LOAD => push_user_event(2),
        ACTION_RESET => push_key(sdl3_sys::scancode::SDL_SCANCODE_F12, false),
        ACTION_EXIT => push_user_event(3),
        ACTION_RESTART => {
            RESTART.store(true, Ordering::Relaxed);
            push_user_event(3);
        }
        _ => {}
    }
    super::entry::log(&format!("pause: menu closed, action {action}"));
}

/// cheats.json is keyed by the header of the original file. gopher64 rewrites that header in memory
/// for games with a compatibility patch, so the loaded ROM is only a fallback.
fn game_crc(device: &device::Device) -> String {
    let mut cached = GAME_CRC.lock().unwrap_or_else(|e| e.into_inner());
    cached
        .get_or_insert_with(|| {
            device
                .ui
                .config
                .ui
                .recent_roms
                .first() // lib.rs puts the running game first
                .and_then(|path| super::entry::rom_crc(std::path::Path::new(path)).ok())
                .unwrap_or_else(|| ui::storage::get_game_crc(&device.cart.rom))
        })
        .clone()
}

/// One cheat in the menu. Choice 0 is off, then one choice per option, or 1 for a plain cheat.
struct CheatRow {
    name: &'static str,
    options: Vec<&'static str>,
    choice: i32,
}

/// Fills the menu's cheat page and returns the rows in the same order.
fn list_cheats(crc: &str) -> Vec<CheatRow> {
    let Some(game) = super::entry::cheats_db().get(crc) else {
        return Vec::new();
    };
    let config = ui::config::Cheats::new();
    let active = config.cheats.get(crc);
    let c_string = |text: &str| std::ffi::CString::new(text).unwrap_or_default();
    game.iter()
        .map(|(name, data)| {
            let options: Vec<&'static str> = data
                .options
                .iter()
                .flat_map(|options| options.keys().map(String::as_str))
                .collect();
            let choice = match active.and_then(|active| active.get(name)) {
                None => 0,
                Some(_) if options.is_empty() => 1,
                Some(selected) => options
                    .iter()
                    .position(|option| Some(*option) == selected.as_deref())
                    .map_or(0, |index| index as i32 + 1),
            };
            let labels: Vec<_> = options.iter().map(|option| c_string(option)).collect();
            let pointers: Vec<_> = labels.iter().map(|label| label.as_ptr()).collect();
            unsafe {
                g64_pause_add_cheat(
                    c_string(name).as_ptr(),
                    c_string(&data.note).as_ptr(),
                    pointers.as_ptr(),
                    pointers.len() as i32,
                    choice,
                )
            };
            CheatRow {
                name,
                options,
                choice,
            }
        })
        .collect()
}

/// Cheats the player changed: the name, and None for off or the setting stored in cheats.json.
fn changed_cheats(rows: &[CheatRow]) -> Vec<(&'static str, Option<Option<String>>)> {
    rows.iter()
        .enumerate()
        .filter_map(|(index, row)| {
            let choice = unsafe { g64_pause_cheat_choice(index as i32) };
            (choice != row.choice).then(|| {
                let option = row.options.get((choice - 1).max(0) as usize);
                let setting = (choice > 0).then(|| option.map(|option| option.to_string()));
                (row.name, setting)
            })
        })
        .collect()
}

fn apply_cheats(
    device: &mut device::Device,
    crc: &str,
    changes: Vec<(&'static str, Option<Option<String>>)>,
) {
    super::entry::log(&format!("pause: {} cheat(s) changed", changes.len()));
    let mut config = ui::config::Cheats::new();
    let mut settings = config.cheats.remove(crc).unwrap_or_default();
    for (name, setting) in changes {
        match setting {
            Some(option) => settings.insert(name.to_string(), option),
            None => settings.remove(name),
        };
    }
    if !settings.is_empty() {
        config.cheats.insert(crc.to_string(), settings.clone());
    }
    drop(config); // writes cheats.json

    // cheats::init only adds to the list.
    device.cheats.cheats.clear();
    device.cheats.enabled = false;
    cheats::init(device, crc, settings);
    if !device.cheats.enabled {
        ui::video::onscreen_message("Cheats disabled", ui::video::MESSAGE_LENGTH_MESSAGE_SHORT);
    }
}

fn present() {
    ui::video::render_frame();
    ui::video::update_screen();
    super::time::precise_sleep(Duration::from_millis(12));
}

/// Pumps events and returns the held menu buttons, or None when the game must stop.
fn poll(ui: &mut ui::Ui) -> Option<u32> {
    unsafe { sdl3_sys::events::SDL_PumpEvents() };
    ui::input::get(ui, 0); // also handles controllers that connect or disconnect
    retroachievements::do_idle();
    // Hotkeys pressed in the menu are discarded here.
    if !unsafe { ui::video::rdp_check_callback() }.emu_running {
        return None;
    }
    let controller = &ui.input.controllers[0];
    let mut buttons = n64_buttons(controller.last_key_state);
    if !controller.game_controller.is_null()
        && unsafe {
            sdl3_sys::gamepad::SDL_GetGamepadButton(
                controller.game_controller,
                sdl3_sys::gamepad::SDL_GAMEPAD_BUTTON_EAST,
            )
        }
    {
        buttons |= BACK;
    }
    if REQUESTED.swap(false, Ordering::Relaxed) {
        buttons |= CLOSE;
    }
    Some(buttons)
}

/// Menu buttons from the N64 controller word, so remapped pads, keyboards and remote input work.
fn n64_buttons(keys: u32) -> u32 {
    use ui::input_profile::{A_BUTTON, B_BUTTON, D_DPAD, L_DPAD, R_DPAD, START_BUTTON, U_DPAD};
    let x = (keys >> 16) as u8 as i8;
    let y = (keys >> 24) as u8 as i8;
    let mut buttons = 0;
    for (active, button) in [
        (keys & (1 << U_DPAD) != 0 || y > 45, UP),
        (keys & (1 << D_DPAD) != 0 || y < -45, DOWN),
        (keys & (1 << L_DPAD) != 0 || x < -45, LEFT),
        (keys & (1 << R_DPAD) != 0 || x > 45, RIGHT),
        (keys & (1 << A_BUTTON) != 0, ACCEPT),
        (keys & (1 << B_BUTTON) != 0, BACK),
        (keys & (1 << START_BUTTON) != 0, CLOSE),
    ] {
        if active {
            buttons |= button;
        }
    }
    buttons
}

fn saved_at(ui: &ui::Ui, slot: usize) -> i64 {
    let path = ui
        .storage
        .paths
        .savestate_file_path
        .with_extension(format!("state{slot}"));
    std::fs::metadata(path)
        .and_then(|metadata| metadata.modified())
        .ok()
        .and_then(|time| time.duration_since(std::time::UNIX_EPOCH).ok())
        .map_or(0, |time| time.as_secs() as i64)
}

fn read_settings(video: &ui::config::Video) -> [i32; 8] {
    [
        video.upscale as i32,
        video.scaling_filter as i32,
        video.crt.into(),
        video.ssaa.into(),
        video.integer_scaling.into(),
        video.widescreen.into(),
        video.vsync.into(),
        (std::env::var("G64_SHOW_FPS").as_deref() != Ok("0")).into(),
    ]
}

/// Settings that only affect the final blit. The others wait for a restart: loading a state rebuilds
/// the renderer parameters from this config, so it must keep matching the live renderer.
fn apply_live(ui: &mut ui::Ui, settings: &[i32; 8]) {
    let video = &mut ui.config.video;
    video.scaling_filter = settings[1] as u32;
    video.crt = settings[2] != 0;
    video.integer_scaling = settings[4] != 0;
    video.widescreen = settings[5] != 0;
    ui.video.widescreen = video.widescreen;
    let show_fps = settings[7] != 0;
    unsafe {
        ui::video::rdp_set_scaling_filter(video.scaling_filter);
        g64_uwp_set_live_video(video.crt, video.integer_scaling, video.widescreen, show_fps);
        std::env::set_var("G64_SHOW_FPS", if show_fps { "1" } else { "0" });
    }
    // The launcher reads this file (Shell::set_show_fps).
    let _ = std::fs::write(
        super::root().join("shell-fps.txt"),
        if show_fps { "1" } else { "0" },
    );
}

fn push_user_event(code: i32) {
    let mut event: sdl3_sys::events::SDL_Event = Default::default();
    event.user.r#type = u32::from(sdl3_sys::events::SDL_EVENT_USER);
    event.user.code = code;
    unsafe { sdl3_sys::events::SDL_PushEvent(&mut event) };
}

fn push_key(scancode: sdl3_sys::scancode::SDL_Scancode, alt: bool) {
    let mut event: sdl3_sys::events::SDL_Event = Default::default();
    event.key.r#type = sdl3_sys::events::SDL_EVENT_KEY_DOWN;
    event.key.scancode = scancode;
    event.key.down = true;
    if alt {
        event.key.r#mod = sdl3_sys::keycode::SDL_KMOD_LALT;
    }
    unsafe { sdl3_sys::events::SDL_PushEvent(&mut event) };
}

fn push_slot_key(slot: i32) {
    use sdl3_sys::scancode::*;
    const DIGITS: [SDL_Scancode; 10] = [
        SDL_SCANCODE_0,
        SDL_SCANCODE_1,
        SDL_SCANCODE_2,
        SDL_SCANCODE_3,
        SDL_SCANCODE_4,
        SDL_SCANCODE_5,
        SDL_SCANCODE_6,
        SDL_SCANCODE_7,
        SDL_SCANCODE_8,
        SDL_SCANCODE_9,
    ];
    push_key(DIGITS[slot.clamp(0, 9) as usize], true);
}
