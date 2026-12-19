#![allow(non_camel_case_types)]
#![allow(improper_ctypes)]

#[cfg(target_arch = "aarch64")]
#[derive(Copy, Clone)]
#[allow(dead_code)]
pub struct __m128i(std::arch::aarch64::int64x2_t);
#[cfg(target_arch = "aarch64")]
include!(concat!(env!("OUT_DIR"), "/simd_bindings.rs"));
#[cfg(target_arch = "x86_64")]
use std::arch::x86_64::*;

const N64_EXTENSIONS_UNCOMPRESSED: [&str; 8] =
    ["n64", "v64", "z64", "bin", "N64", "V64", "Z64", "BIN"];

use rand::{Rng, SeedableRng};

use crate::{cheats, netplay, retroachievements, ui};
use std::io::Read;

pub mod ai;
pub mod cache;
pub mod cart;
pub mod controller;
pub mod cop0;
pub mod cop1;
pub mod cop2;
pub mod cpu;
pub mod cpu_instructions;
pub mod events;
pub mod exceptions;
pub mod fpu_instructions;
pub mod is_viewer;
pub mod memory;
pub mod mi;
pub mod pi;
pub mod pif;
pub mod rdp;
pub mod rdram;
pub mod ri;
pub mod rsp_cpu;
pub mod rsp_interface;
pub mod rsp_su_instructions;
pub mod rsp_vu_instructions;
pub mod si;
pub mod tlb;
pub mod unmapped;
pub mod vi;

// UWP-PORT NOTE (upstream-PR candidate, not a cfg hook): run_game and get_rom_contents now return
// a Result / propagate None instead of panicking on video-init failure or missing/malformed ROMs.
// This changes the desktop/Android failure path and should be proposed upstream by hand. Tracked
// under "Fidelity deviations requiring ongoing review" in docs/xbox-port/00-upstream-fidelity-rules.md.
pub fn run_game(
    device: &mut Device,
    rom_contents: &[u8],
    game_settings: ui::GameSettings,
    ra_config: retroachievements::RAConfig,
    netplay_config: Option<netplay::NetplayConfig>,
) -> std::io::Result<()> {
    device.cpu.overclock = game_settings.overclock;
    if game_settings.disable_expansion_pak {
        device.rdram.size = 0x400000;
    }
    if let Some(slot) = game_settings.load_savestate_slot {
        device.ui.storage.save_state_slot = slot;
        device.ui.savestate.load_state = true;
    }

    cart::rom::init(device, rom_contents); // cart needs to come before rdram

    // rdram pointer is shared with parallel-rdp and retroachievements
    rdram::init(device);

    ui::video::init(device, netplay_config.is_some())?;
    // UWP-PORT: UWP bring-up diagnostics to the host log (D-07)
    #[cfg(target_vendor = "uwp")]
    ui::uwp::entry::log("initializing audio");
    ui::audio::init(device);
    // UWP-PORT: UWP bring-up diagnostics to the host log (D-07)
    #[cfg(target_vendor = "uwp")]
    ui::uwp::entry::log("audio initialized; initializing input");
    ui::input::init(device, netplay_config.is_some());
    // UWP-PORT: UWP bring-up diagnostics to the host log (D-07)
    #[cfg(target_vendor = "uwp")]
    ui::uwp::entry::log("input initialized; initializing emulated hardware");

    // must be after video init
    if let Some(netplay_config) = &netplay_config {
        device.netplay = netplay::init(
            device,
            netplay_config,
            cart::rom::is_system_pal(rom_contents),
        );
        if device.netplay.is_none() {
            ui::input::close(&mut device.ui);
            ui::audio::close(&mut device.ui);
            ui::video::close(&device.ui);
            return Ok(());
        }
    }

    init_rng_rtc(device, game_settings.rng_seed);

    // must be after video init
    let (discord_watch_tx, discord_handle) = if ra_config.enabled && device.netplay.is_none() {
        retroachievements::load_game(rom_contents, rom_contents.len(), ra_config.rich_presence)
    } else {
        (None, None)
    };

    mi::init(device);
    pif::init(device);
    if pif::vru_enabled(device) {
        controller::vru::init(device);
    }
    memory::init(device);
    cache::init(device);
    rsp_interface::init(device);
    rdp::init(device);
    cpu::init(device);
    vi::init(device);

    ui::storage::init(&mut device.ui, &device.cart.rom);
    ui::storage::load_saves(&mut device.ui, &mut device.netplay, device.cart.cic_seed);
    ui::storage::format_saves(device);

    if !retroachievements::get_hardcore() {
        cheats::init(
            device,
            &ui::storage::get_game_crc(rom_contents),
            game_settings.cheats,
        );
    }

    // UWP-PORT: UWP bring-up diagnostics to the host log (D-07)
    #[cfg(target_vendor = "uwp")]
    ui::uwp::entry::log("entering emulated CPU loop");
    // UWP-PORT: restore in-RAM resume snapshot when returning from the UWP menu (D-14)
    #[cfg(target_vendor = "uwp")]
    ui::uwp::resume::maybe_restore(device);
    cpu::run(device);

    // UWP-PORT: capture in-RAM resume snapshot before tearing down video/RA on menu exit (D-14)
    #[cfg(target_vendor = "uwp")]
    ui::uwp::resume::capture(device);

    retroachievements::unload_game(discord_watch_tx, discord_handle);

    ui::storage::write_saves(device);

    if let Some(netplay) = &mut device.netplay {
        netplay::close(netplay);
    }

    ui::input::close(&mut device.ui);
    ui::audio::close(&mut device.ui);
    ui::video::close(&device.ui);
    Ok(())
}

fn set_rng() -> rand::rngs::Xoshiro256PlusPlus {
    rand::rngs::Xoshiro256PlusPlus::try_from_rng(&mut rand::rngs::SysRng).unwrap()
}

fn init_rng_rtc(device: &mut Device, fixed_rng_seed: Option<u64>) {
    let mut rng_seed = fixed_rng_seed.unwrap_or_else(|| set_rng().next_u64());
    if let Some(netplay) = &mut device.netplay {
        if netplay.player_number == 0 {
            netplay::send_rng(netplay, rng_seed);
        } else {
            rng_seed = netplay::receive_rng(netplay);
        }
    }
    device.rng = rand::rngs::Xoshiro256PlusPlus::seed_from_u64(rng_seed);

    device.cart.rtc_timestamp = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .unwrap()
        .as_secs() as i64;
    if let Some(netplay) = &mut device.netplay {
        if netplay.player_number == 0 {
            netplay::send_rtc(netplay, device.cart.rtc_timestamp);
        } else {
            device.cart.rtc_timestamp = netplay::receive_rtc(netplay);
        }
    }
}

// UWP-PORT NOTE (upstream-PR candidate, not a cfg hook): the length checks below harden swap_rom
// against short/odd ROMs that previously panicked in try_into().unwrap(). This changes
// desktop/Android behavior (panic -> None) and should be proposed upstream by hand, not kept as a
// fork-only divergence. Tracked under "Fidelity deviations requiring ongoing review" in
// docs/xbox-port/00-upstream-fidelity-rules.md.
fn swap_rom(contents: Vec<u8>) -> Option<Vec<u8>> {
    if contents.len() < 0x1000 {
        return None;
    }
    let test = u32::from_be_bytes(contents[0..4].try_into().unwrap());
    if test == 0x80371240 {
        // z64
        Some(contents)
    } else if test == 0x37804012 {
        // v64
        if !contents.len().is_multiple_of(2) {
            return None;
        }
        let mut data: Vec<u8> = vec![0; contents.len()];
        for i in (0..contents.len()).step_by(2) {
            let temp = u16::from_ne_bytes(contents[i..i + 2].try_into().unwrap());
            data[i..i + 2].copy_from_slice(&temp.to_be_bytes());
        }
        Some(data)
    } else if test == 0x40123780 {
        // n64
        if !contents.len().is_multiple_of(4) {
            return None;
        }
        let mut data: Vec<u8> = vec![0; contents.len()];
        for i in (0..contents.len()).step_by(4) {
            let temp = u32::from_ne_bytes(contents[i..i + 4].try_into().unwrap());
            data[i..i + 4].copy_from_slice(&temp.to_be_bytes());
        }
        Some(data)
    } else {
        None
    }
}

pub fn get_rom_contents(file_path: &std::path::PathBuf) -> Option<Vec<u8>> {
    let mut contents = vec![];
    let extension = file_path.extension().unwrap_or_default();
    // UWP-PORT: the host stages the ROM as a fixed-name file (gopher64-staged.rom) whose extension
    // is lost, so sniff zip/7z magic bytes to recover the format. Also enabled under `test`. (D-10)
    #[cfg(any(target_vendor = "uwp", all(test, not(target_os = "android"))))]
    let extension = if file_path
        .file_name()
        .is_some_and(|name| name == "gopher64-staged.rom")
    {
        let mut header = [0; 6];
        std::fs::File::open(file_path)
            .ok()?
            .read_exact(&mut header)
            .ok()?;
        if matches!(&header[..4], b"PK\x03\x04" | b"PK\x05\x06" | b"PK\x07\x08") {
            std::ffi::OsStr::new("zip")
        } else if header == *b"7z\xbc\xaf\x27\x1c" {
            std::ffi::OsStr::new("7z")
        } else {
            extension
        }
    } else {
        extension
    };
    if extension.eq_ignore_ascii_case("zip") {
        #[cfg(target_os = "android")]
        let zip_file = ui::android::get_file_from_uri(file_path)?;
        #[cfg(not(target_os = "android"))]
        let zip_file = std::fs::File::open(file_path).ok()?;
        let mut archive = zip::ZipArchive::new(zip_file).ok()?;
        for i in 0..archive.len() {
            let mut file = archive.by_index(i).ok()?;
            if let Some(extension) = file
                .enclosed_name()?
                .extension()
                .and_then(|ext| ext.to_str())
                && N64_EXTENSIONS_UNCOMPRESSED.contains(&extension)
            {
                file.read_to_end(&mut contents).ok()?;
                break;
            }
        }
    } else if extension.eq_ignore_ascii_case("7z") {
        #[cfg(target_os = "android")]
        let sevenz_file = ui::android::get_file_from_uri(file_path)?;
        #[cfg(not(target_os = "android"))]
        let sevenz_file = std::fs::File::open(file_path).ok()?;
        let mut archive =
            sevenz_rust2::ArchiveReader::new(sevenz_file, sevenz_rust2::Password::empty()).ok()?;

        let mut found = false;
        archive
            .for_each_entries(
                &mut |entry: &sevenz_rust2::ArchiveEntry, reader: &mut dyn std::io::Read| {
                    if !found
                        && let Some(extension) = std::path::Path::new(entry.name())
                            .extension()
                            .and_then(|ext| ext.to_str())
                        && N64_EXTENSIONS_UNCOMPRESSED.contains(&extension)
                    {
                        reader.read_to_end(&mut contents)?;
                        found = true;
                    } else {
                        //skip other files
                        std::io::copy(reader, &mut std::io::sink())?;
                    }
                    Ok(true)
                },
            )
            .ok()?;
    } else {
        #[cfg(target_os = "android")]
        let mut file = ui::android::get_file_from_uri(file_path)?;
        #[cfg(not(target_os = "android"))]
        let mut file = std::fs::File::open(file_path).ok()?;
        file.read_to_end(&mut contents).ok()?;
    }

    if contents.is_empty() {
        None
    } else {
        swap_rom(contents)
    }
}

#[cfg(all(test, not(target_os = "android")))]
mod rom_loading_tests {
    use super::{get_rom_contents, swap_rom};
    use std::io::{Cursor, Write};

    struct TempFile(std::path::PathBuf);

    impl TempFile {
        fn new(extension: &str, data: &[u8]) -> Self {
            let id = std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos();
            let path = std::env::temp_dir().join(format!("gopher64-{id}-{extension}.{extension}"));
            let mut file = std::fs::File::create_new(&path).unwrap();
            file.write_all(data).unwrap();
            Self(path)
        }
    }

    impl Drop for TempFile {
        fn drop(&mut self) {
            let _ = std::fs::remove_file(&self.0);
        }
    }

    #[test]
    fn valid_raw_and_compressed_roms_still_load() {
        let mut rom = vec![0; 0x1000];
        rom[..4].copy_from_slice(&0x80371240u32.to_be_bytes());

        let raw = TempFile::new("z64", &rom);
        assert_eq!(get_rom_contents(&raw.0).unwrap(), rom);

        let mut zip = zip::ZipWriter::new(Cursor::new(Vec::new()));
        zip.start_file("ignored.txt", zip::write::SimpleFileOptions::default())
            .unwrap();
        zip.write_all(b"ignored").unwrap();
        zip.start_file("game.z64", zip::write::SimpleFileOptions::default())
            .unwrap();
        zip.write_all(&rom).unwrap();
        let zipped = TempFile::new("zip", &zip.finish().unwrap().into_inner());
        assert_eq!(get_rom_contents(&zipped.0).unwrap(), rom);

        let mut seven = sevenz_rust2::ArchiveWriter::new(Cursor::new(Vec::new())).unwrap();
        let entry = sevenz_rust2::ArchiveEntry {
            name: "game.z64".into(),
            ..Default::default()
        };
        seven
            .push_archive_entry(entry, Some(Cursor::new(&rom)))
            .unwrap();
        let archived = TempFile::new("7z", &seven.finish().unwrap().into_inner());
        assert_eq!(get_rom_contents(&archived.0).unwrap(), rom);
    }

    #[test]
    fn fixed_staging_file_accepts_raw_zip_and_7z_replacements() {
        struct StagingDir(std::path::PathBuf);
        impl Drop for StagingDir {
            fn drop(&mut self) {
                let _ = std::fs::remove_file(self.0.join("gopher64-staged.rom"));
                let _ = std::fs::remove_dir(&self.0);
            }
        }

        let id = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .unwrap()
            .as_nanos();
        let directory = StagingDir(std::env::temp_dir().join(format!("gopher64-staging-{id}")));
        std::fs::create_dir(&directory.0).unwrap();
        let path = directory.0.join("gopher64-staged.rom");
        let mut rom = vec![0; 0x1000];
        rom[..4].copy_from_slice(&0x80371240u32.to_be_bytes());

        let mut zip = zip::ZipWriter::new(Cursor::new(Vec::new()));
        zip.start_file("game.z64", zip::write::SimpleFileOptions::default())
            .unwrap();
        zip.write_all(&rom).unwrap();
        let zip = zip.finish().unwrap().into_inner();

        let mut seven = sevenz_rust2::ArchiveWriter::new(Cursor::new(Vec::new())).unwrap();
        let entry = sevenz_rust2::ArchiveEntry {
            name: "game.z64".into(),
            ..Default::default()
        };
        seven
            .push_archive_entry(entry, Some(Cursor::new(&rom)))
            .unwrap();
        let seven = seven.finish().unwrap().into_inner();

        for data in [&rom, &zip, &seven] {
            std::fs::write(&path, data).unwrap();
            assert_eq!(get_rom_contents(&path).unwrap(), rom);
        }
    }

    #[test]
    fn malformed_archives_return_none() {
        for extension in ["zip", "7z"] {
            let file = TempFile::new(extension, b"not an archive");
            assert!(get_rom_contents(&file.0).is_none());
        }
    }

    #[test]
    fn missing_roms_and_archives_return_none() {
        let missing =
            std::env::temp_dir().join(format!("gopher64-missing-rom-{}", std::process::id()));
        for extension in ["n64", "zip", "7z"] {
            assert!(get_rom_contents(&missing.with_extension(extension)).is_none());
        }
    }

    #[test]
    fn short_and_misaligned_roms_return_none() {
        assert!(swap_rom(vec![0x80, 0x37, 0x12, 0x40]).is_none());
        let mut v64 = vec![0; 0x1001];
        v64[..4].copy_from_slice(&[0x37, 0x80, 0x40, 0x12]);
        assert!(swap_rom(v64).is_none());
        let mut n64 = vec![0; 0x1002];
        n64[..4].copy_from_slice(&[0x40, 0x12, 0x37, 0x80]);
        assert!(swap_rom(n64).is_none());
    }

    #[test]
    fn supported_byte_orders_remain_supported() {
        for header in [
            [0x80, 0x37, 0x12, 0x40],
            [0x37, 0x80, 0x40, 0x12],
            [0x40, 0x12, 0x37, 0x80],
        ] {
            let mut data = vec![0; 0x1000];
            data[..4].copy_from_slice(&header);
            assert_eq!(swap_rom(data).unwrap()[..4], [0x80, 0x37, 0x12, 0x40]);
        }
    }
}

#[derive(serde::Serialize, serde::Deserialize)]
pub struct Device {
    #[serde(skip)]
    pub netplay: Option<netplay::Netplay>,
    #[serde(skip)]
    pub bk2_playback: Option<controller::bk2::Playback>,
    #[serde(skip)]
    pub ui: ui::Ui,
    pub byte_swap: usize,
    pub cpu: cpu::Cpu,
    pub pif: pif::Pif,
    pub cart: cart::Cart,
    pub memory: memory::Memory,
    pub rsp: rsp_interface::Rsp,
    pub rdp: rdp::Rdp,
    pub rdram: rdram::Rdram,
    pub mi: mi::Mi,
    pub pi: pi::Pi,
    pub vi: vi::Vi,
    pub ai: ai::Ai,
    pub si: si::Si,
    pub ri: ri::Ri,
    pub rng: rand::rngs::Xoshiro256PlusPlus,
    pub vru: controller::vru::Vru,
    pub transferpaks: [controller::transferpak::TransferPak; 4],
    pub cheats: cheats::Cheats,
}

pub fn zero_m128i() -> __m128i {
    unsafe { _mm_setzero_si128() }
}

impl Device {
    pub fn clone_state(&mut self, device: &Device) {
        self.rng.clone_from(&device.rng);
        self.cpu.clone_from(&device.cpu);
        self.pif.clone_from(&device.pif);
        self.cart.clone_state_from(&device.cart);
        self.memory.clone_from(&device.memory);
        self.rsp.clone_from(&device.rsp);
        self.rdp.clone_from(&device.rdp);
        self.rdram.clone_state_from(&device.rdram);
        self.mi.clone_from(&device.mi);
        self.pi.clone_from(&device.pi);
        self.vi.clone_from(&device.vi);
        self.ai.clone_from(&device.ai);
        self.si.clone_from(&device.si);
        self.ri.clone_from(&device.ri);
        self.vru.clone_from(&device.vru);
        for (dst, src) in self.transferpaks.iter_mut().zip(device.transferpaks.iter()) {
            dst.clone_state_from(src);
        }
        self.cheats.clone_from(&device.cheats);
    }

    pub fn new(with_ui: bool) -> Box<Device> {
        let mut byte_swap: usize = 0;
        let test: [u8; 4] = [1, 2, 3, 4];
        // if the host computer is little endian, that means the RDRAM will be stored as little endian
        // when accessing bytes in RDRAM, we need to swap them by XORing with the byte_swap value (3)
        if u32::from_le_bytes(test) == u32::from_ne_bytes(test) {
            byte_swap = 3;
        }
        Box::new(Device {
            netplay: None,
            bk2_playback: None,
            ui: if with_ui {
                ui::Ui::new()
            } else {
                ui::Ui::default()
            },
            byte_swap,
            cpu: cpu::Cpu {
                cop0: cop0::Cop0 {
                    regs: [0; cop0::COP0_REGS_COUNT],
                    reg_write_masks: [0; cop0::COP0_REGS_COUNT],
                    reg_latch: 0,
                    is_event: false,
                    instrs: [cop0::reserved; 32],
                    instrs2: [cop0::reserved; 64],
                    tlb_lut_w: rustc_hash::FxHashMap::default(),
                    tlb_lut_r: rustc_hash::FxHashMap::default(),
                    tlb_cache_r: tlb::TlbCache::default(),
                    tlb_cache_w: tlb::TlbCache::default(),
                    // UWP-PORT: flat page-table mirror for the x86_64 dynarec (D-30).
                    #[cfg(any(target_vendor = "uwp", all(test, not(target_os = "android"))))]
                    tlb_flat: tlb::TlbFlat::default(),
                    tlb_entries: [tlb::TlbEntry {
                        mask: 0,
                        vpn2: 0,
                        region: 0,
                        g: 0,
                        asid: 0,
                        pfn_even: 0,
                        c_even: 0,
                        d_even: 0,
                        v_even: 0,
                        pfn_odd: 0,
                        c_odd: 0,
                        d_odd: 0,
                        v_odd: 0,
                        start_even: 0,
                        end_even: 0,
                        phys_even: 0,
                        start_odd: 0,
                        end_odd: 0,
                        phys_odd: 0,
                    }; 32],
                },
                cop1: cop1::Cop1 {
                    fcr0: 0,
                    fcr31: 0,
                    fgr: [0; 32],
                    instrs: [cop1::unimplemented; 32],
                    b_instrs: [cop1::unimplemented; 32],
                    s_instrs: [cop1::unimplemented; 64],
                    d_instrs: [cop1::unimplemented; 64],
                    w_instrs: [cop1::unimplemented; 64],
                    l_instrs: [cop1::unimplemented; 64],
                },
                cop2: cop2::Cop2 {
                    instrs: [cop2::reserved; 32],
                    reg_latch: 0,
                },
                branch_state: cpu::BranchState {
                    state: cpu::State::Step,
                    pc: 0,
                },
                gpr: [0; 32],
                clock_rate: 0,
                pc: 0xBFC00000,
                pc_phys: 0,
                llbit: false,
                overclock: false,
                lo: 0,
                hi: 0,
                running: false,
                instrs: [cop0::reserved; 64],
                special_instrs: [cop0::reserved; 64],
                regimm_instrs: [cop0::reserved; 32],
                events: [events::Event {
                    enabled: false,
                    count: u64::MAX,
                }; events::EVENT_TYPE_COUNT],
                next_event_count: u64::MAX,
                next_event: events::EVENT_TYPE_NONE,
            },
            pif: pif::Pif {
                rom: [0; 1984],
                ram: [0; 64],
                channels: [pif::PifChannel {
                    header: None,
                    process: None,
                    pak_type: controller::PakType::None,
                    change_pak: controller::PakType::None,
                }; 5],
            },
            cart: cart::Cart {
                rom: Vec::new(),
                is_viewer_buffer: vec![0; 0xFFFF],
                pal: false,
                latch: 0,
                cic_seed: 0,
                rtc_timestamp: 0,
                rtc: cart::AfRtc { control: 0x0200 },
                sc64: cart::sc64::Sc64 {
                    regs: [0; cart::sc64::SC64_REGS_COUNT],
                    regs_locked: true,
                    cfg: [0; cart::sc64::SC64_CFG_COUNT],
                    sector: 0,
                    buffer: vec![0; 8192],
                    writeback_sector: vec![0; 256],
                    usb_buffer: vec![],
                    usb_read_type: 0,
                    usb_read_size: 0,
                    usb_next_read: 0,
                },
                flashram: cart::sram::Flashram {
                    mode: cart::sram::FlashramMode::ReadArray,
                    erase_setup: cart::sram::FlashramEraseSetup::None,
                    page_buf: [0xff; cart::sram::FLASHRAM_PAGE_SIZE],
                },
            },
            memory: memory::Memory {
                fast_read: [unmapped::read_mem_fast; 0x2000],
                memory_map_read: [unmapped::read_mem; 0x2000],
                memory_map_write: [unmapped::write_mem; 0x2000],
                icache: [cache::ICache {
                    valid: false,
                    index: 0,
                    tag: 0,
                    words: [0; 8],
                    instruction: [cop0::reserved; 8],
                }; 512],
                dcache: [cache::DCache {
                    valid: false,
                    dirty: false,
                    tag: 0,
                    index: 0,
                    words: [0; 4],
                }; 512],
            },
            rdram: rdram::Rdram {
                mem: rdram::AlignedRdram::default(),
                size: 0x800000,
                regs: [[0; rdram::RDRAM_REGS_COUNT]; 4],
            },
            rsp: rsp_interface::Rsp {
                cpu: rsp_cpu::Cpu {
                    instructions: [rsp_cpu::Instructions {
                        func: rsp_su_instructions::reserved,
                        opcode: 0,
                        instruction_type: rsp_cpu::InstructionType::Su,
                    }; 0x1000 / 4],
                    last_instruction_type: rsp_cpu::InstructionType::Su,
                    instruction_type: rsp_cpu::InstructionType::Su,
                    pipeline_full: false,
                    branch_state: rsp_cpu::BranchState {
                        state: cpu::State::Step,
                        pc: 0,
                    },
                    broken: false,
                    running: false,
                    sync_point: false,
                    cycle_counter: 0,
                    gpr: [0; 32],
                    vpr: unsafe { [_mm_setzero_si128(); 32] },
                    reciprocals: [0; 512],
                    inverse_square_roots: [0; 512],
                    divdp: false,
                    divin: 0,
                    divout: 0,
                    shuffle: unsafe { [_mm_setzero_si128(); 16] },
                    vcol: unsafe { _mm_setzero_si128() },
                    vcoh: unsafe { _mm_setzero_si128() },
                    vccl: unsafe { _mm_setzero_si128() },
                    vcch: unsafe { _mm_setzero_si128() },
                    vce: unsafe { _mm_setzero_si128() },
                    accl: unsafe { _mm_setzero_si128() },
                    accm: unsafe { _mm_setzero_si128() },
                    acch: unsafe { _mm_setzero_si128() },
                    special_instrs: [rsp_su_instructions::reserved; 64],
                    regimm_instrs: [rsp_su_instructions::reserved; 32],
                    cop0_instrs: [rsp_su_instructions::reserved; 32],
                    cop2_instrs: [rsp_su_instructions::reserved; 16],
                    lwc2_instrs: [rsp_su_instructions::reserved; 32],
                    swc2_instrs: [rsp_su_instructions::reserved; 32],
                    instrs: [rsp_su_instructions::reserved; 64],
                    vec_instrs: [rsp_vu_instructions::reserved; 64],
                },
                regs: [0; rsp_interface::SP_REGS_COUNT],
                regs2: [0; rsp_interface::SP_REGS2_COUNT],
                mem: [0; 0x2000],
                last_status_value: None,
                run_after_dma: false,
                pending_status: 0,
                fifo: [rsp_interface::RspDma {
                    dir: rsp_interface::DmaDir::None,
                    length: 0,
                    memaddr: 0,
                    dramaddr: 0,
                }; 2],
            },
            rdp: rdp::Rdp {
                regs_dpc: [0; rdp::DPC_REGS_COUNT],
                regs_dps: [0; rdp::DPS_REGS_COUNT],
                wait_frozen: false,
                last_status_value: 0,
            },
            mi: mi::Mi {
                regs: [0; mi::MI_REGS_COUNT],
            },
            pi: pi::Pi {
                regs: [0; pi::PI_REGS_COUNT],
            },
            ai: ai::Ai {
                regs: [0; ai::AI_REGS_COUNT],
                last_read: 0,
                freq: 33600,
                delayed_carry: false,
                fifo: [ai::AiDma {
                    address: 0,
                    length: 0,
                    duration: 0,
                }; 2],
            },
            si: si::Si {
                regs: [0; si::SI_REGS_COUNT],
                transfer: None,
            },
            ri: ri::Ri {
                regs: [0; ri::RI_REGS_COUNT],
                ram_init: false,
            },
            vi: vi::Vi::default(),
            vru: controller::vru::Vru {
                status: 0,
                voice_state: 0,
                load_offset: 0,
                voice_init: 0,
                word_buffer: [0; 40],
                words: Vec::new(),
                talking: false,
            },
            rng: set_rng(),
            transferpaks: [
                controller::transferpak::TransferPak::default(),
                controller::transferpak::TransferPak::default(),
                controller::transferpak::TransferPak::default(),
                controller::transferpak::TransferPak::default(),
            ],
            cheats: cheats::Cheats {
                cheats: vec![],
                boot: true,
                enabled: false,
            },
        })
    }
}
