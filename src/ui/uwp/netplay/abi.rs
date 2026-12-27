// UWP-PORT: C ABI of the netplay rooms for the shell, the host and the live probe. (D-46)
// Keep the structs in step with uwp/shell/netplay_abi.h.

use super::link::{self, Invite};
use super::lobby::{
    Command, Game, HostSetup, Launch, Lobby, Phase, View, clean_name, lan_only_ice,
};
use super::signal::RoomSignalling;
use super::stats;
use crate::{device, ui};
use matchbox_socket::WebRtcSocketBuilder;
use std::ffi::{CStr, c_char};
use std::net::SocketAddrV4;
use std::sync::{Arc, Mutex, OnceLock};
use std::time::{Duration, Instant};

/// Outlives every game: the room stays open while the emulator starts and stops.
fn runtime() -> &'static tokio::runtime::Runtime {
    static RUNTIME: OnceLock<tokio::runtime::Runtime> = OnceLock::new();
    RUNTIME.get_or_init(|| {
        tokio::runtime::Builder::new_multi_thread()
            .worker_threads(2)
            .thread_name("netplay-room")
            .enable_all()
            .build()
            .expect("netplay runtime")
    })
}

#[derive(Default)]
struct Session {
    lobby: Option<Lobby>,
    found: link::Found,
    discovery: Option<tokio::task::JoinHandle<()>>,
    launch: Option<Launch>,
    /// The next emulator run belongs to `launch`.
    armed: bool,
    left_by_player: bool,
}

static SESSION: Mutex<Option<Session>> = Mutex::new(None);

fn session<T>(action: impl FnOnce(&mut Session) -> T) -> T {
    let mut session = SESSION.lock().unwrap_or_else(|e| e.into_inner());
    action(session.get_or_insert_default())
}

fn log(message: &str) {
    super::super::entry::log(&format!("netplay: {message}"));
}

unsafe fn text(value: *const c_char) -> String {
    if value.is_null() {
        return String::new();
    }
    unsafe { CStr::from_ptr(value) }
        .to_string_lossy()
        .into_owned()
}

fn put<const N: usize>(target: &mut [u8; N], value: &str) {
    let mut length = value.len().min(N - 1);
    while !value.is_char_boundary(length) {
        length -= 1;
    }
    *target = [0; N];
    target[..length].copy_from_slice(&value.as_bytes()[..length]);
}

#[repr(C)]
pub struct CMember {
    id: [u8; 24],
    name: [u8; 20],
    is_self: bool,
    is_host: bool,
    ready: bool,
    trouble: bool,
    ping_ms: i32,
}

#[repr(C)]
pub struct CView {
    /// -1 no room, then `Phase`.
    phase: i32,
    internet: i32,
    router: i32,
    member_count: i32,
    pending_count: i32,
    max: i32,
    delay: i32,
    cheats: i32,
    host: bool,
    delay_automatic: bool,
    playing: bool,
    code: [u8; 16],
    direct_code: [u8; 24],
    game: [u8; 128],
    crc: [u8; 40],
    hash: [u8; 72],
    blocker: [u8; 128],
    message: [u8; 256],
    members: [CMember; 4],
    pending: [CMember; 4],
}

#[repr(C)]
pub struct CRoom {
    code: [u8; 16],
    host: [u8; 20],
    game: [u8; 128],
    players: i32,
    max: i32,
    same_version: bool,
}

fn current_view() -> Option<View> {
    session(|session| session.lobby.as_ref().map(Lobby::view))
}

/// # Safety
/// `out` must point to a writable `CView`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_netplay_view(out: *mut CView) {
    // Every field is an integer, a bool or bytes, so zero is a valid value.
    let mut result: CView = unsafe { std::mem::zeroed() };
    result.phase = -1;
    if let Some(view) = current_view() {
        result.phase = view.phase as i32;
        result.internet = view.internet as i32;
        result.router = view.router as i32;
        result.max = view.max as i32;
        result.delay = view.delay as i32;
        result.cheats = view.game.cheats.len() as i32;
        result.host = view.host;
        result.delay_automatic = view.delay_automatic;
        result.playing = view.playing;
        put(&mut result.code, &view.code);
        put(
            &mut result.direct_code,
            view.direct_code.as_deref().unwrap_or(""),
        );
        put(&mut result.game, &view.game.title);
        put(&mut result.crc, &view.game.crc);
        put(&mut result.hash, &view.game.hash);
        put(&mut result.blocker, &view.blocker);
        put(&mut result.message, &view.message);
        for (target, member) in result.members.iter_mut().zip(&view.members) {
            put(&mut target.id, &member.id);
            put(&mut target.name, &clean_name(&member.name));
            target.is_self = member.is_self;
            target.is_host = member.is_host;
            target.ready = member.ready;
            target.trouble = member.trouble;
            target.ping_ms = member.ping_ms.map_or(-1, |ping| ping as i32);
            result.member_count += 1;
        }
        for (target, member) in result.pending.iter_mut().zip(&view.pending) {
            put(&mut target.id, &member.id);
            put(&mut target.name, &clean_name(&member.name));
            result.pending_count += 1;
        }
    }
    if !out.is_null() {
        unsafe { out.write(result) };
    }
}

/// Everything about the room and the running game as JSON, for the live probe. Free the result with
/// `gopher64_uwp_string_free`.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_netplay_json() -> *mut c_char {
    let (rooms, links) = session(|session| {
        let rooms: Vec<_> = session
            .found
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .iter()
            .map(|(room, ip, _)| serde_json::json!({"room": room, "address": ip.to_string()}))
            .collect();
        let links = session.lobby.as_ref().map(|lobby| {
            use std::sync::atomic::Ordering::Relaxed;
            (
                lobby.link.relays.load(Relaxed),
                lobby.link.sockets.load(Relaxed),
            )
        });
        (rooms, links)
    });
    let json = serde_json::json!({
        "version": super::lobby::version(),
        "room": current_view(),
        "relays": links.map(|links| links.0),
        "sockets": links.map(|links| links.1),
        "found": rooms,
        "game": stats::get(),
    });
    std::ffi::CString::new(json.to_string())
        .unwrap_or_default()
        .into_raw()
}

/// Looks for rooms on the local network while the page is open.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_netplay_discover(enabled: bool) {
    session(|session| {
        if !enabled {
            if let Some(task) = session.discovery.take() {
                task.abort();
            }
        } else if session.discovery.is_none() {
            session.found = Default::default();
            session.discovery = Some(runtime().spawn(link::discover(session.found.clone())));
        }
    });
}

/// # Safety
/// `out` must point to `capacity` writable `CRoom` values.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_netplay_rooms(out: *mut CRoom, capacity: i32) -> i32 {
    let found = session(|session| session.found.clone());
    let found = found.lock().unwrap_or_else(|e| e.into_inner());
    let mut count = 0;
    for (room, _, _) in found.iter().take(capacity.max(0) as usize) {
        let mut entry: CRoom = unsafe { std::mem::zeroed() };
        put(&mut entry.code, &room.code);
        put(&mut entry.host, &clean_name(&room.host));
        put(&mut entry.game, &room.game);
        entry.players = room.players as i32;
        entry.max = room.max as i32;
        entry.same_version = room.version == super::lobby::version();
        unsafe { out.add(count).write(entry) };
        count += 1;
    }
    count as i32
}

/// Reads a ROM and writes what identifies it. Slow; call it on a worker thread.
///
/// # Safety
/// `path` must be a C string, `crc` 40 writable bytes and `hash` 72 writable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_netplay_identify(
    path: *const c_char,
    crc: *mut [u8; 40],
    hash: *mut [u8; 72],
) -> bool {
    let path = std::path::PathBuf::from(unsafe { text(path) });
    let Some(contents) = device::get_rom_contents(&path) else {
        return false;
    };
    unsafe {
        put(&mut *crc, &ui::storage::get_game_crc(&contents));
        put(&mut *hash, &device::cart::rom::calculate_hash(&contents));
    }
    true
}

fn replace_lobby(create: impl FnOnce(&Session) -> Lobby) {
    let _guard = runtime().enter();
    session(|session| {
        if let Some(old) = session.lobby.take() {
            old.command(Command::Leave);
        }
        session.launch = None;
        session.armed = false;
        session.lobby = Some(create(session));
    });
}

/// Opens a room with the emulation settings and cheats of this console.
///
/// # Safety
/// The strings must be C strings or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_netplay_create(
    name: *const c_char,
    title: *const c_char,
    crc: *const c_char,
    hash: *const c_char,
    max: i32,
    internet: bool,
) {
    let config = ui::config::Config::new();
    let crc = unsafe { text(crc) };
    let setup = HostSetup {
        name: unsafe { text(name) },
        game: Game {
            title: unsafe { text(title) },
            hash: unsafe { text(hash) },
            overclock: config.emulation.overclock,
            disable_expansion_pak: config.emulation.disable_expansion_pak,
            cheats: ui::config::Cheats::new()
                .cheats
                .get(&crc)
                .cloned()
                .unwrap_or_default(),
            crc,
        },
        max: max.max(2) as usize,
        internet,
    };
    log(&format!("room opened, internet {internet}, {max} players"));
    replace_lobby(|_| Lobby::host(setup));
}

/// False when the code is not valid.
///
/// # Safety
/// The strings must be C strings or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_netplay_join(
    code: *const c_char,
    name: *const c_char,
) -> bool {
    let Some(invite) = link::parse_invite(&unsafe { text(code) }) else {
        return false;
    };
    let name = unsafe { text(name) };
    replace_lobby(|session| {
        let lan = match &invite {
            Invite::Room(code) => session
                .found
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .iter()
                .find(|(room, _, _)| room.code == *code)
                .map(|(room, ip, _)| SocketAddrV4::new(*ip, room.port)),
            Invite::Direct(..) => None,
        };
        log(match (&invite, lan) {
            (Invite::Direct(..), _) => "joining by direct code",
            (_, Some(_)) => "joining on the local network",
            _ => "joining over the internet",
        });
        Lobby::join(invite, lan, name)
    });
    true
}

/// `command`: accept, refuse, kick (with a member id), delay (0-10, or -1 for automatic), ready (0 or
/// 1), start, leave. An empty id means the first player that is waiting.
///
/// # Safety
/// The strings must be C strings or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_netplay_command(
    command: *const c_char,
    id: *const c_char,
    value: i32,
) -> bool {
    let (command, mut id) = unsafe { (text(command), text(id)) };
    if id.is_empty()
        && matches!(command.as_str(), "accept" | "refuse")
        && let Some(first) = current_view().and_then(|view| view.pending.first().cloned())
    {
        id = first.id;
    }
    let command = match command.as_str() {
        "accept" => Command::Answer(id, true),
        "refuse" => Command::Answer(id, false),
        "kick" => Command::Kick(id),
        "delay" => Command::Delay((value >= 0).then_some(value as usize)),
        "ready" => Command::Ready(value != 0),
        "start" => Command::Start,
        "leave" => Command::Leave,
        _ => return false,
    };
    session(|session| {
        let Some(lobby) = &session.lobby else {
            return false;
        };
        let leave = matches!(command, Command::Leave);
        lobby.command(command);
        if leave {
            session.lobby = None;
        }
        true
    })
}

/// Forgets a room that ended, after its message was shown.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_netplay_dismiss() {
    session(|session| {
        if session
            .lobby
            .as_ref()
            .is_some_and(|lobby| lobby.view().phase == Phase::Ended)
        {
            session.lobby = None;
        }
    });
}

/// True once when the host started the game. The caller then runs the emulator.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_netplay_take_launch() -> bool {
    session(|session| {
        let launch = session.lobby.as_ref().and_then(|lobby| {
            lobby
                .view
                .lock()
                .unwrap_or_else(|e| e.into_inner())
                .launch
                .take()
        });
        let taken = launch.is_some();
        if taken {
            session.launch = launch;
        }
        taken
    })
}

/// Makes the next emulator run part of the room.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_netplay_arm() {
    session(|session| session.armed = session.launch.is_some());
}

/// The running game belongs to a room, so View leaves it instead of opening the pause menu.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_netplay_in_game() -> bool {
    session(|session| session.armed)
}

/// The game could not start on this console.
///
/// # Safety
/// `message` must be a C string or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_netplay_launch_failed(message: *const c_char) {
    let message = unsafe { text(message) };
    session(|session| {
        session.launch = None;
        session.armed = false;
        if let Some(lobby) = &session.lobby {
            lobby.command(Command::GameEnded(Some(message)));
        }
    });
}

/// Writes one byte per module (1 is dark) and returns the size of a side, or 0.
///
/// # Safety
/// `content` must be a C string and `out` must have `capacity` writable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_netplay_qr(
    content: *const c_char,
    out: *mut u8,
    capacity: i32,
) -> i32 {
    let content = unsafe { text(content) };
    let Ok(code) = qrcodegen::QrCode::encode_text(&content, qrcodegen::QrCodeEcc::Medium) else {
        return 0;
    };
    let size = code.size();
    if size * size > capacity {
        return 0;
    }
    for y in 0..size {
        for x in 0..size {
            unsafe { *out.add((y * size + x) as usize) = code.get_module(x, y).into() };
        }
    }
    size
}

/// Says goodbye to the other players before the app closes.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_netplay_shutdown() {
    let lobby = session(|session| session.lobby.take());
    if let Some(lobby) = lobby {
        lobby.command(Command::Leave);
        std::thread::sleep(Duration::from_millis(600));
    }
}

// --- Used by the emulator -------------------------------------------------------

/// Command line arguments for a run started from a room.
pub fn launch_args() -> Vec<String> {
    let Some(launch) = session(|session| {
        session.left_by_player = false;
        session.armed.then(|| session.launch.clone()).flatten()
    }) else {
        return Vec::new();
    };
    stats::begin();
    log(&format!(
        "starting {} as player {} of {}, input delay {}",
        launch.scope,
        launch.player + 1,
        launch.players,
        launch.delay
    ));
    let game = &launch.game;
    let mut args = vec![
        "--netplay-server-addr".into(),
        "room".into(),
        "--netplay-player-number".into(),
        launch.player.to_string(),
        "--netplay-number-of-players".into(),
        launch.players.to_string(),
        "--netplay-input-delay".into(),
        launch.delay.to_string(),
        "--overclock".into(),
        game.overclock.to_string(),
        "--disable-expansion-pak".into(),
        game.disable_expansion_pak.to_string(),
    ];
    let cheats = ui::get_dirs().cache_dir.join("netplay-cheats.json");
    let written = serde_json::to_vec(&game.cheats)
        .map_err(std::io::Error::other)
        .and_then(|data| {
            std::fs::create_dir_all(ui::get_dirs().cache_dir)?;
            std::fs::write(&cheats, data)
        });
    if let Err(error) = &written {
        log(&format!("could not write the cheats: {error}"));
    }
    // Also passed when writing failed: starting with other cheats than the friends would desync.
    args.extend(["--cheats".into(), cheats.to_string_lossy().into_owned()]);
    args
}

/// The emulator returned. Tells the room why, so the page can explain it.
pub fn game_ended(error: Option<&str>) {
    session(|session| {
        if !std::mem::take(&mut session.armed) {
            return;
        }
        session.launch = None;
        let stats = stats::get().unwrap_or_default();
        log(&format!(
            "game ended: {}",
            serde_json::to_string(&stats).unwrap_or_default()
        ));
        let message = match error {
            Some(error) => Some(format!("The game could not start: {error}")),
            None if session.left_by_player => None,
            None if !stats.connected => {
                Some("The players could not connect to each other. Try to start again.".into())
            }
            None if stats.disconnected => Some("A player left, so the game ended.".into()),
            None => None,
        };
        if let Some(lobby) = &session.lobby {
            lobby.command(Command::GameEnded(message));
        }
    });
}

/// src/netplay.rs builds the game connection through the room instead of a server.
pub fn configure_socket(builder: WebRtcSocketBuilder) -> WebRtcSocketBuilder {
    session(|session| {
        let (Some(launch), Some(lobby)) = (&session.launch, &session.lobby) else {
            return builder;
        };
        let builder = builder.signaller_builder(Arc::new(RoomSignalling {
            link: lobby.link.clone(),
            scope: launch.scope.clone(),
        }));
        if launch.internet {
            builder
        } else {
            builder.ice_server(lan_only_ice())
        }
    })
}

/// View leaves while the players are still connecting.
pub fn poll_connecting(device: &mut device::Device) {
    ui::input::get(&mut device.ui, 0);
    if super::super::pause::take_request() {
        leave();
    }
}

fn leave() {
    session(|session| session.left_by_player = true);
    super::super::pause::push_exit();
}

static LAST_TAP: Mutex<Option<Instant>> = Mutex::new(None);
static LOST_AT: Mutex<Option<Instant>> = Mutex::new(None);

/// Once per field. Nobody can pause a shared game, so View asks to leave it.
pub fn in_game(netplay: &crate::netplay::Netplay) {
    stats::session(netplay);
    let mut lost = LOST_AT.lock().unwrap_or_else(|e| e.into_inner());
    if !netplay.disconnected {
        *lost = None;
    } else if lost.get_or_insert_with(Instant::now).elapsed() > Duration::from_secs(4) {
        *lost = None;
        super::super::pause::push_exit(); // back to the room; the game cannot continue
    }
    if !super::super::pause::take_request() {
        return;
    }
    let mut last = LAST_TAP.lock().unwrap_or_else(|e| e.into_inner());
    if last.is_some_and(|tap| tap.elapsed() < Duration::from_secs(4)) {
        *last = None;
        leave();
    } else {
        *last = Some(Instant::now());
        ui::video::onscreen_message(
            "A netplay game cannot be paused.\nPress View again to leave. The game ends for everyone.",
            ui::video::MESSAGE_LENGTH_MESSAGE_SHORT,
        );
    }
}
