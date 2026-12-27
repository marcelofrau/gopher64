// UWP-PORT: C ABI entry points called by the C++ host shim (P2). Modelled on the Android
// `gopher64_sdl_main` (src/ui/android.rs), which also drives run() in-process. (D-02)

use crate::{Args, create_runtime, run};
use clap::Parser;
use std::ffi::{CStr, CString, c_char, c_int};
use std::sync::RwLock;

type LogCallback = unsafe extern "C" fn(*const c_char);
static LOG_CALLBACK: RwLock<Option<LogCallback>> = RwLock::new(None);

pub(crate) fn log(message: &str) {
    let callback = *LOG_CALLBACK
        .read()
        .unwrap_or_else(|error| error.into_inner());
    // The host redirects stderr into the same log, so printing too would duplicate every line.
    let Some(callback) = callback else {
        eprintln!("[rust] {message}");
        return;
    };
    let sanitized = message.replace('\0', "\\0");
    if let Ok(message) = CString::new(sanitized) {
        unsafe { callback(message.as_ptr()) };
    }
}

/// Register a host callback that copies each message before returning.
/// Pass null to unregister it before destroying host logging state.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_set_log_callback(callback: Option<LogCallback>) {
    *LOG_CALLBACK
        .write()
        .unwrap_or_else(|error| error.into_inner()) = callback;
}

/// UWP-PORT: Forward native renderer diagnostics to the host's timestamped log.
///
/// # Safety
/// A non-null `message` must be a valid NUL-terminated string for this call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_log_native(message: *const std::ffi::c_char) {
    if !message.is_null() {
        log(&unsafe { std::ffi::CStr::from_ptr(message) }.to_string_lossy());
    }
}

fn argv_to_strings(argc: c_int, argv: *mut *mut c_char) -> Vec<String> {
    if argc <= 0 || argv.is_null() {
        return Vec::new();
    }
    unsafe {
        (0..argc as usize)
            .map(|i| CStr::from_ptr(*argv.add(i)).to_string_lossy().into_owned())
            .collect()
    }
}

/// Install a panic hook that logs the message before the process aborts. With
/// `panic = "abort"` on UWP there is no unwinding, so this is the only chance to record it.
fn install_panic_hook() {
    std::panic::set_hook(Box::new(|info| {
        log(&format!("panic: {info}"));
    }));
}

/// SDL log callback: route SDL's own category logging to the host log. SDL's default handler
/// writes to stderr/OutputDebugString, which is invisible on a retail Xbox, so without this the
/// `[sdl]` diagnostics are lost.
unsafe extern "C" fn sdl_log_output(
    _userdata: *mut std::ffi::c_void,
    _category: c_int,
    _priority: sdl3_sys::log::SDL_LogPriority,
    message: *const c_char,
) {
    if !message.is_null() {
        log(&format!(
            "[sdl] {}",
            unsafe { CStr::from_ptr(message) }.to_string_lossy()
        ));
    }
}

fn install_sdl_log_hook() {
    unsafe {
        sdl3_sys::log::SDL_SetLogOutputFunction(Some(sdl_log_output), std::ptr::null_mut());
    }
}

/// Set the storage root (external drive or LocalState). Call before `gopher64_uwp_main`.
/// `root` is a UTF-8, NUL-terminated path. A null pointer is ignored.
///
/// # Safety
/// `root` must be a valid NUL-terminated C string or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_set_root(root: *const c_char) {
    if root.is_null() {
        return;
    }
    let path = unsafe { CStr::from_ptr(root) }
        .to_string_lossy()
        .into_owned();
    super::set_root(std::path::PathBuf::from(path));
}

/// Entry point: parse argv like the CLI, then run the emulator on this thread (D-06).
/// Returns 0 on success, 1 on error.
///
/// # Safety
/// `argv` must point to `argc` valid NUL-terminated C strings, or be null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_main(argc: c_int, argv: *mut *mut c_char) -> c_int {
    install_panic_hook();
    install_sdl_log_hook();
    log(&format!(
        "entry started: gopher64 {} ({} Rust build)",
        env!("GIT_DESCRIBE").trim(),
        if cfg!(debug_assertions) {
            "debug"
        } else {
            "release"
        }
    ));

    let (close_tx, handle) = create_runtime();
    let _guard = handle.enter();

    let mut raw = argv_to_strings(argc, argv);
    raw.extend(super::netplay::abi::launch_args()); // empty outside a netplay room (D-46)
    let args = match Args::try_parse_from(raw) {
        Ok(args) => args,
        Err(err) => {
            log(&format!("failed to parse arguments: {err}"));
            super::netplay::abi::game_ended(Some("invalid arguments"));
            let _ = close_tx.send(());
            return 1;
        }
    };

    let result = run(args, argc as usize);
    log("run returned; stopping runtime");
    super::netplay::abi::game_ended(result.as_ref().err().map(|e| e.to_string()).as_deref());
    if let Err(err) = result {
        let _ = close_tx.send(());
        log(&format!("error running game: {err}"));
        return 1;
    }

    let _ = close_tx.send(());
    log("entry returned successfully");
    0
}

// --- Config C ABI for the gamepad shell (P5) ---------------------------------
// The shell reads/writes config.json as opaque JSON text; the schema stays owned by
// src/ui/config.rs, which parses this same file at boot. These are pure file I/O under the
// injected root, so they work before any game is running and never touch the renderer.

static LAST_ERROR: RwLock<Option<CString>> = RwLock::new(None);

fn set_last_error(message: String) {
    if let Ok(cstring) = CString::new(message) {
        *LAST_ERROR
            .write()
            .unwrap_or_else(|error| error.into_inner()) = Some(cstring);
    }
}

/// Return the current config.json as a newly allocated UTF-8 C string (caller frees with
/// `gopher64_uwp_string_free`). Returns null and sets the last error if it cannot be read.
/// An absent file yields "{}" so the shell can start from defaults.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_config_get() -> *mut c_char {
    let path = crate::ui::get_dirs().config_dir.join("config.json");
    let text = match std::fs::read_to_string(&path) {
        Ok(text) => text,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => "{}".to_string(),
        Err(err) => {
            set_last_error(format!("config_get: {err}"));
            return std::ptr::null_mut();
        }
    };
    match CString::new(text) {
        Ok(cstring) => cstring.into_raw(),
        Err(err) => {
            set_last_error(format!("config_get: {err}"));
            std::ptr::null_mut()
        }
    }
}

/// Overwrite config.json with `json` (NUL-terminated UTF-8). Returns true on success; on
/// failure returns false and sets the last error. The caller is expected to pass valid JSON;
/// gopher64 validates the schema when it reloads at the next boot.
///
/// # Safety
/// `json` must be a valid NUL-terminated C string or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_config_set(json: *const c_char) -> bool {
    if json.is_null() {
        set_last_error("config_set: null json".to_string());
        return false;
    }
    let text = unsafe { CStr::from_ptr(json) }
        .to_string_lossy()
        .into_owned();
    // Reject obviously invalid JSON before touching the file, so a bad write can't corrupt config.
    if serde_json::from_str::<serde_json::Value>(&text).is_err() {
        set_last_error("config_set: not valid JSON".to_string());
        return false;
    }
    let dir = crate::ui::get_dirs().config_dir;
    if let Err(err) = std::fs::create_dir_all(&dir) {
        set_last_error(format!("config_set: {err}"));
        return false;
    }
    if let Err(err) = std::fs::write(dir.join("config.json"), text) {
        set_last_error(format!("config_set: {err}"));
        return false;
    }
    true
}

/// Return the last error message set by a config call (never null; empty if none). The returned
/// pointer is owned by Rust and valid until the next config call on any thread; copy it.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_last_error() -> *const c_char {
    static EMPTY: &[u8] = b"\0";
    let guard = LAST_ERROR.read().unwrap_or_else(|error| error.into_inner());
    match guard.as_ref() {
        Some(cstring) => cstring.as_ptr(),
        None => EMPTY.as_ptr() as *const c_char,
    }
}

/// Free a string returned by `gopher64_uwp_config_get`.
///
/// # Safety
/// `ptr` must be a pointer previously returned by `gopher64_uwp_config_get`, or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_string_free(ptr: *mut c_char) {
    if !ptr.is_null() {
        drop(unsafe { CString::from_raw(ptr) });
    }
}

fn config_value() -> serde_json::Value {
    // Config::new() supplies gopher64's defaults for a missing or outdated config.json.
    serde_json::to_value(crate::ui::config::Config::new()).unwrap_or_default()
}

/// Read a boolean (as 0/1) or integer setting by JSON pointer, e.g. "/video/upscale" or
/// "/input/controller_enabled/1". Unknown keys return false and set the last error.
///
/// # Safety
/// `pointer` must be a valid NUL-terminated C string and `out` a valid pointer, or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_config_get_int(
    pointer: *const c_char,
    out: *mut i64,
) -> bool {
    if pointer.is_null() || out.is_null() {
        set_last_error("config_get_int: null argument".to_string());
        return false;
    }
    let pointer = unsafe { CStr::from_ptr(pointer) }.to_string_lossy();
    match config_value()
        .pointer(&pointer)
        .and_then(super::config_json::int_of)
    {
        Some(value) => {
            unsafe { *out = value };
            true
        }
        None => {
            set_last_error(format!("config_get_int: no integer setting at {pointer}"));
            false
        }
    }
}

/// Write a boolean (non-zero = true) or integer setting by JSON pointer. The result must still
/// deserialize as gopher64's Config, so a bad key or out-of-range value never reaches the file.
///
/// # Safety
/// `pointer` must be a valid NUL-terminated C string or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_config_set_int(pointer: *const c_char, value: i64) -> bool {
    if pointer.is_null() {
        set_last_error("config_set_int: null pointer".to_string());
        return false;
    }
    let pointer = unsafe { CStr::from_ptr(pointer) }.to_string_lossy();
    let mut root = config_value();
    if !super::config_json::set_int(&mut root, &pointer, value) {
        set_last_error(format!("config_set_int: no integer setting at {pointer}"));
        return false;
    }
    let config = match serde_json::from_value::<crate::ui::config::Config>(root) {
        Ok(config) => config,
        Err(err) => {
            set_last_error(format!("config_set_int: {err}"));
            return false;
        }
    };
    let text = match serde_json::to_string_pretty(&config) {
        Ok(text) => text,
        Err(err) => {
            set_last_error(format!("config_set_int: {err}"));
            return false;
        }
    };
    let dir = crate::ui::get_dirs().config_dir;
    // Write then rename, so a kill mid-write cannot leave a truncated config.json behind
    // (Config::new() would silently fall back to defaults and drop the input profiles).
    let temp = dir.join("config.json.tmp");
    if let Err(err) = std::fs::create_dir_all(&dir)
        .and_then(|_| std::fs::write(&temp, text))
        .and_then(|_| std::fs::rename(&temp, dir.join("config.json")))
    {
        set_last_error(format!("config_set_int: {err}"));
        return false;
    }
    true
}

/// Read a string setting by JSON pointer, e.g. "/input/gb_rom_path/0". Caller frees with
/// `gopher64_uwp_string_free`. Returns null if the pointer does not resolve to a string.
///
/// # Safety
/// `pointer` must be a valid NUL-terminated C string or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_config_get_str(pointer: *const c_char) -> *mut c_char {
    if pointer.is_null() {
        set_last_error("config_get_str: null pointer".to_string());
        return std::ptr::null_mut();
    }
    let pointer = unsafe { CStr::from_ptr(pointer) }.to_string_lossy();
    let Some(value) = config_value()
        .pointer(&pointer)
        .and_then(|v| v.as_str())
        .map(str::to_string)
    else {
        set_last_error(format!("config_get_str: no string setting at {pointer}"));
        return std::ptr::null_mut();
    };
    match CString::new(value) {
        Ok(cstring) => cstring.into_raw(),
        Err(err) => {
            set_last_error(format!("config_get_str: {err}"));
            std::ptr::null_mut()
        }
    }
}

/// Write a string setting by JSON pointer (validated by deserializing `Config`).
///
/// # Safety
/// `pointer` and `value` must be valid NUL-terminated C strings or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_config_set_str(
    pointer: *const c_char,
    value: *const c_char,
) -> bool {
    if pointer.is_null() || value.is_null() {
        set_last_error("config_set_str: null argument".to_string());
        return false;
    }
    let pointer = unsafe { CStr::from_ptr(pointer) }.to_string_lossy();
    let value = unsafe { CStr::from_ptr(value) }
        .to_string_lossy()
        .into_owned();
    let mut root = config_value();
    let Some(slot) = root.pointer_mut(&pointer) else {
        set_last_error(format!("config_set_str: no setting at {pointer}"));
        return false;
    };
    if !slot.is_string() {
        set_last_error(format!(
            "config_set_str: setting at {pointer} is not a string"
        ));
        return false;
    }
    *slot = serde_json::Value::String(value);
    let config = match serde_json::from_value::<crate::ui::config::Config>(root) {
        Ok(config) => config,
        Err(err) => {
            set_last_error(format!("config_set_str: {err}"));
            return false;
        }
    };
    let text = match serde_json::to_string_pretty(&config) {
        Ok(text) => text,
        Err(err) => {
            set_last_error(format!("config_set_str: {err}"));
            return false;
        }
    };
    let dir = crate::ui::get_dirs().config_dir;
    let temp = dir.join("config.json.tmp");
    if let Err(err) = std::fs::create_dir_all(&dir)
        .and_then(|_| std::fs::write(&temp, text))
        .and_then(|_| std::fs::rename(&temp, dir.join("config.json")))
    {
        set_last_error(format!("config_set_str: {err}"));
        return false;
    }
    true
}

/// Reset emulator settings to upstream defaults by removing `config.json`.
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_config_reset() -> bool {
    let path = crate::ui::get_dirs().config_dir.join("config.json");
    match std::fs::remove_file(&path) {
        Ok(()) => true,
        Err(err) if err.kind() == std::io::ErrorKind::NotFound => true,
        Err(err) => {
            set_last_error(format!("config_reset: {err}"));
            false
        }
    }
}

// --- Cheats C ABI for the gamepad shell (P5) ---------------------------------

pub(crate) fn cheats_db() -> &'static crate::cheats::Cheat {
    static DB: std::sync::OnceLock<crate::cheats::Cheat> = std::sync::OnceLock::new();
    DB.get_or_init(|| {
        serde_json::from_slice::<crate::cheats::Cheat>(include_bytes!("../../../data/cheats.json"))
            .unwrap_or_default()
    })
}

fn is_uncompressed_n64_ext(ext: &str) -> bool {
    ext.eq_ignore_ascii_case("z64")
        || ext.eq_ignore_ascii_case("v64")
        || ext.eq_ignore_ascii_case("n64")
        || ext.eq_ignore_ascii_case("bin")
}

fn normalize_n64_header(buf: &mut [u8; 64]) -> bool {
    if buf[0] == 0x80 && buf[1] == 0x37 && buf[2] == 0x12 && buf[3] == 0x40 {
        true
    } else if buf[0] == 0x37 && buf[1] == 0x80 && buf[2] == 0x40 && buf[3] == 0x12 {
        for chunk in buf.chunks_exact_mut(2) {
            chunk.swap(0, 1);
        }
        true
    } else if buf[0] == 0x40 && buf[1] == 0x12 && buf[2] == 0x37 && buf[3] == 0x80 {
        for chunk in buf.chunks_exact_mut(4) {
            chunk.reverse();
        }
        true
    } else {
        false
    }
}

fn read_header_from_reader(reader: &mut dyn std::io::Read) -> Option<[u8; 64]> {
    let mut header = [0u8; 64];
    let mut filled = 0usize;
    while filled < 64 {
        match reader.read(&mut header[filled..]) {
            Ok(0) => return None,
            Ok(n) => filled += n,
            Err(_) => return None,
        }
    }
    Some(header)
}

fn read_rom_header_bytes(path: &std::path::Path) -> Option<[u8; 64]> {
    let ext = path.extension().and_then(|e| e.to_str()).unwrap_or("");
    if ext.eq_ignore_ascii_case("zip") {
        let file = std::fs::File::open(path).ok()?;
        let mut archive = zip::ZipArchive::new(file).ok()?;
        for i in 0..archive.len() {
            let mut entry = archive.by_index(i).ok()?;
            let entry_ext = entry
                .enclosed_name()
                .and_then(|p| p.extension().and_then(|e| e.to_str()).map(str::to_string))
                .unwrap_or_default();
            if is_uncompressed_n64_ext(&entry_ext) {
                return read_header_from_reader(&mut entry);
            }
        }
        None
    } else if ext.eq_ignore_ascii_case("7z") {
        let file = std::fs::File::open(path).ok()?;
        let mut archive =
            sevenz_rust2::ArchiveReader::new(file, sevenz_rust2::Password::empty()).ok()?;
        let mut found: Option<[u8; 64]> = None;
        let _ = archive.for_each_entries(
            &mut |entry: &sevenz_rust2::ArchiveEntry, reader: &mut dyn std::io::Read| {
                if found.is_none() {
                    let entry_ext = std::path::Path::new(entry.name())
                        .extension()
                        .and_then(|e| e.to_str())
                        .unwrap_or("");
                    if is_uncompressed_n64_ext(entry_ext) {
                        found = read_header_from_reader(reader);
                        // Stop iterating immediately once the 64-byte header is read.
                        return Ok(false);
                    }
                    let _ = std::io::copy(reader, &mut std::io::sink());
                }
                Ok(true)
            },
        );
        found
    } else {
        let mut file = std::fs::File::open(path).ok()?;
        read_header_from_reader(&mut file)
    }
}

/// The cheat key of a ROM file, before gopher64 applies compatibility patches to its header.
pub(crate) fn rom_crc(path: &std::path::Path) -> Result<String, &'static str> {
    let mut header = read_rom_header_bytes(path).ok_or("could not read N64 header from file")?;
    if !normalize_n64_header(&mut header) {
        return Err("unrecognized N64 ROM magic");
    }
    Ok(crate::ui::storage::get_game_crc(&header))
}

/// Extract the gopher64 CRC key ("{CRC1:08X}-{CRC2:08X}-C:{COUNTRY:02X}") from a staged ROM
/// file (.z64, .v64, .n64, .bin, .zip, or .7z). Caller frees the result with
/// `gopher64_uwp_string_free`. Returns null on failure.
///
/// # Safety
/// `path` must be a valid NUL-terminated UTF-8 C string or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_rom_crc(path: *const c_char) -> *mut c_char {
    if path.is_null() {
        set_last_error("rom_crc: null path".to_string());
        return std::ptr::null_mut();
    }
    let path_str = unsafe { CStr::from_ptr(path) }.to_string_lossy();
    let crc = match rom_crc(std::path::Path::new(path_str.as_ref())) {
        Ok(crc) => crc,
        Err(err) => {
            set_last_error(format!("rom_crc: {err}"));
            return std::ptr::null_mut();
        }
    };
    match CString::new(crc) {
        Ok(cstring) => cstring.into_raw(),
        Err(err) => {
            set_last_error(format!("rom_crc: {err}"));
            std::ptr::null_mut()
        }
    }
}

#[derive(serde::Serialize)]
struct ShellCheatEntry {
    name: String,
    note: String,
    enabled: bool,
    selected: String,
    options: Vec<String>,
}

/// Return a JSON array of cheats available for `crc` along with their current enabled/option
/// state from `cheats.json`. Caller frees the result with `gopher64_uwp_string_free`.
///
/// # Safety
/// `crc` must be a valid NUL-terminated UTF-8 C string or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_cheats_for_crc(crc: *const c_char) -> *mut c_char {
    if crc.is_null() {
        return CString::new("[]").unwrap().into_raw();
    }
    let crc_str = unsafe { CStr::from_ptr(crc) }.to_string_lossy();
    let active = crate::ui::config::Cheats::new();
    let game_active = active.cheats.get(crc_str.as_ref());
    let mut entries = Vec::new();
    if let Some(game_cheats) = cheats_db().get(crc_str.as_ref()) {
        for (name, data) in game_cheats.iter() {
            let (enabled, selected) = match game_active.and_then(|m| m.get(name)) {
                Some(opt) => (true, opt.clone().unwrap_or_default()),
                None => (false, String::new()),
            };
            let options = data
                .options
                .as_ref()
                .map(|m| m.keys().cloned().collect::<Vec<_>>())
                .unwrap_or_default();
            entries.push(ShellCheatEntry {
                name: name.clone(),
                note: data.note.clone(),
                enabled,
                selected,
                options,
            });
        }
    }
    let json = serde_json::to_string(&entries).unwrap_or_else(|_| "[]".to_string());
    match CString::new(json) {
        Ok(cstring) => cstring.into_raw(),
        Err(err) => {
            set_last_error(format!("cheats_for_crc: {err}"));
            std::ptr::null_mut()
        }
    }
}

/// Enable, disable, or change the option of a single cheat for `crc`, persisting to `cheats.json`.
///
/// # Safety
/// `crc`, `name`, and `option` must be valid NUL-terminated UTF-8 C strings (or null for `option`).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_cheat_set(
    crc: *const c_char,
    name: *const c_char,
    option: *const c_char,
    enabled: bool,
) -> bool {
    if crc.is_null() || name.is_null() {
        set_last_error("cheat_set: null argument".to_string());
        return false;
    }
    let crc_str = unsafe { CStr::from_ptr(crc) }
        .to_string_lossy()
        .into_owned();
    let name_str = unsafe { CStr::from_ptr(name) }
        .to_string_lossy()
        .into_owned();
    let opt_str = if option.is_null() {
        String::new()
    } else {
        unsafe { CStr::from_ptr(option) }
            .to_string_lossy()
            .into_owned()
    };

    let mut cheats = crate::ui::config::Cheats::new();
    let mut game_cheats = cheats.cheats.remove(&crc_str).unwrap_or_default();
    if enabled {
        let opt = if opt_str.is_empty() {
            None
        } else {
            Some(opt_str)
        };
        game_cheats.insert(name_str, opt);
    } else {
        game_cheats.remove(&name_str);
    }
    if !game_cheats.is_empty() {
        cheats.cheats.insert(crc_str, game_cheats);
    }
    true
}

/// Clear all cheats for `crc` (or every game if `crc` is null/empty), persisting to `cheats.json`.
///
/// # Safety
/// `crc` must be a valid NUL-terminated UTF-8 C string or null.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_cheats_clear(crc: *const c_char) -> bool {
    let mut cheats = crate::ui::config::Cheats::new();
    if crc.is_null() {
        cheats.cheats.clear();
    } else {
        let crc_str = unsafe { CStr::from_ptr(crc) }.to_string_lossy();
        if crc_str.is_empty() {
            cheats.cheats.clear();
        } else {
            cheats.cheats.remove(crc_str.as_ref());
        }
    }
    true
}

// --- RetroAchievements ROM helper C ABI for the gamepad shell (P5) -----------

pub type RomBytesCallback = unsafe extern "C" fn(*const u8, usize, *mut std::ffi::c_void);

/// Load and byte-swap a local ROM file (.z64/.v64/.n64/.bin/.zip/.7z) to big-endian .z64 bytes
/// via `device::get_rom_contents` and pass the buffer to `callback` so the shell can compute
/// the RetroAchievements MD5 hash for compressed archives.
///
/// # Safety
/// `path` must be a valid NUL-terminated UTF-8 C string or null; `callback` must tolerate
/// receiving `userdata`.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn gopher64_uwp_with_rom_bytes(
    path: *const c_char,
    callback: Option<RomBytesCallback>,
    userdata: *mut std::ffi::c_void,
) -> bool {
    if path.is_null() {
        set_last_error("with_rom_bytes: null path".to_string());
        return false;
    }
    let Some(callback) = callback else {
        set_last_error("with_rom_bytes: null callback".to_string());
        return false;
    };
    let path_str = unsafe { CStr::from_ptr(path) }.to_string_lossy();
    let file_path = std::path::PathBuf::from(path_str.as_ref());
    let Some(contents) = crate::device::get_rom_contents(&file_path) else {
        set_last_error("with_rom_bytes: could not extract ROM contents".to_string());
        return false;
    };
    unsafe { callback(contents.as_ptr(), contents.len(), userdata) };
    true
}

// --- In-RAM menu Resume C ABI (P5) -------------------------------------------

#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_has_resume() -> bool {
    super::resume::has_snapshot()
}

#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_request_resume() -> bool {
    super::resume::request_resume()
}

/// True once after the pause menu asked to restart the renderer (D-45).
#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_take_restart() -> bool {
    super::pause::take_restart()
}

#[unsafe(no_mangle)]
pub extern "C" fn gopher64_uwp_clear_resume() {
    super::resume::clear();
}
