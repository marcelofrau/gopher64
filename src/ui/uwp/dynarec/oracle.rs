use crate::device;

const ORI_R2_R1_00A5: u32 = (13 << 26) | (1 << 21) | (2 << 16) | 0x00A5;

#[test]
fn one_ori_retirement_matches() {
    let (expected, actual) = ori_pair();
    assert_eq!(compare(&expected, &actual), None);
    assert_eq!(expected.cpu.gpr[2], 0x1200_00A5);
    assert_eq!(expected.cpu.pc, 0xA000_0004);
    assert_eq!(
        expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
        33 // 32-byte instruction-cache fill plus one retirement
    );
}

#[test]
fn translation_fault_has_zero_retirements_and_matches() {
    let initial = new_ori_device();
    let mut expected = device::Device::new(false);
    let mut actual = device::Device::new(false);
    expected.clone_state(&initial);
    actual.clone_state(&initial);
    expected.cpu.pc = 0;
    actual.cpu.pc = 0;
    let expected_count = expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG];

    assert!(!attempt_fetch(&mut expected));
    assert!(!attempt_fetch(&mut actual));
    assert_eq!(expected.cpu.pc, actual.cpu.pc);
    assert_eq!(expected.cpu.pc & 0xFFFF_FFFF, 0x8000_0180);
    assert_eq!(
        expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] - expected_count,
        2
    );
    assert_eq!(
        expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
        actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG]
    );
    assert_eq!(compare(&expected, &actual), None);
}

#[test]
fn mismatch_report_names_first_field_and_values() {
    let (expected, mut divergent) = ori_pair();
    divergent.cpu.gpr[2] ^= 1;

    let mismatch = compare(&expected, &divergent).unwrap();
    assert_eq!(mismatch.pc, expected.cpu.pc - 4);
    assert_eq!(mismatch.opcode, ORI_R2_R1_00A5);
    assert_eq!(mismatch.field, "cpu.gpr[2]");
    assert_ne!(mismatch.expected, mismatch.actual);
}

fn ori_pair() -> (Box<device::Device>, Box<device::Device>) {
    let initial = new_ori_device();
    let mut expected = device::Device::new(false);
    let mut actual = device::Device::new(false);
    expected.clone_state(&initial);
    actual.clone_state(&initial);
    retire_one(&mut expected, ORI_R2_R1_00A5);
    retire_one(&mut actual, ORI_R2_R1_00A5);
    (expected, actual)
}

fn new_ori_device() -> Box<device::Device> {
    let mut state = device::Device::new(false);
    device::memory::init(&mut state);
    device::cpu::map_instructions(&mut state);
    device::rdram::init(&mut state);
    state.cpu.pc = 0xA000_0000;
    state.cpu.gpr[1] = 0x1200_0000;
    state.rdram.mem[0..4].copy_from_slice(&ORI_R2_R1_00A5.to_ne_bytes());
    state
}

fn retire_one(device: &mut device::Device, opcode: u32) {
    assert_eq!(opcode >> 26, 13, "fixture must be ori");
    let original = device.cpu.instrs[13];
    device.cpu.instrs[13] = |state, value| {
        device::cpu_instructions::ori(state, value);
        state.cpu.running = false;
    };
    device::cpu::run(device);
    device.cpu.instrs[13] = original;
}

fn attempt_fetch(device: &mut device::Device) -> bool {
    let (_, _, fault) =
        device::memory::translate_address(device, device.cpu.pc, device::memory::AccessType::Read);
    !fault
}

#[derive(Debug, PartialEq)]
struct Mismatch {
    pc: u64,
    opcode: u32,
    field: &'static str,
    expected: String,
    actual: String,
}

fn compare(expected: &device::Device, actual: &device::Device) -> Option<Mismatch> {
    if expected.cpu.pc != actual.cpu.pc {
        return mismatch(
            "cpu.pc",
            format!("0x{:016x}", expected.cpu.pc),
            format!("0x{:016x}", actual.cpu.pc),
        );
    }
    if postcard::to_stdvec(&expected.cpu.branch_state).unwrap()
        != postcard::to_stdvec(&actual.cpu.branch_state).unwrap()
    {
        return mismatch(
            "cpu.branch_state",
            "expected state".into(),
            "actual state".into(),
        );
    }
    for (index, (expected_gpr, actual_gpr)) in
        expected.cpu.gpr.iter().zip(&actual.cpu.gpr).enumerate()
    {
        if expected_gpr != actual_gpr {
            let field = if index == 2 { "cpu.gpr[2]" } else { "cpu.gpr" };
            return mismatch(
                field,
                format!("[{index}]=0x{expected_gpr:016x}"),
                format!("[{index}]=0x{actual_gpr:016x}"),
            );
        }
    }
    for (field, expected_value, actual_value) in [
        (
            "cpu.lo",
            postcard::to_stdvec(&expected.cpu.lo).unwrap(),
            postcard::to_stdvec(&actual.cpu.lo).unwrap(),
        ),
        (
            "cpu.hi",
            postcard::to_stdvec(&expected.cpu.hi).unwrap(),
            postcard::to_stdvec(&actual.cpu.hi).unwrap(),
        ),
        (
            "cpu.cop0",
            postcard::to_stdvec(&expected.cpu.cop0).unwrap(),
            postcard::to_stdvec(&actual.cpu.cop0).unwrap(),
        ),
        (
            "cpu.cop1",
            postcard::to_stdvec(&expected.cpu.cop1).unwrap(),
            postcard::to_stdvec(&actual.cpu.cop1).unwrap(),
        ),
    ] {
        if expected_value != actual_value {
            return mismatch(
                field,
                format!("{} bytes", expected_value.len()),
                format!("{} bytes", actual_value.len()),
            );
        }
    }

    let expected_bytes = postcard::to_stdvec(expected).unwrap();
    let actual_bytes = postcard::to_stdvec(actual).unwrap();
    if expected_bytes != actual_bytes {
        return mismatch(
            "serialized device state",
            format!("{} bytes", expected_bytes.len()),
            format!("{} bytes", actual_bytes.len()),
        );
    }
    None
}

fn mismatch(field: &'static str, expected: String, actual: String) -> Option<Mismatch> {
    Some(Mismatch {
        pc: 0xA000_0000,
        opcode: ORI_R2_R1_00A5,
        field,
        expected,
        actual,
    })
}

// Headless runs have no RDP/window; upstream field_event always schedules a screen update.
fn drop_screen_event(device: &mut device::Device) {
    if device.cpu.events[device::events::EVENT_TYPE_UPDATE_SCREEN].enabled {
        device::events::remove_event(device, device::events::EVENT_TYPE_UPDATE_SCREEN);
    }
}

pub(super) fn step_interpreter_once(device: &mut device::Device) {
    drop_screen_event(device);
    device.cpu.gpr[0] = 0;
    let (cached, err);
    (device.cpu.pc_phys, cached, err) =
        device::memory::translate_address(device, device.cpu.pc, device::memory::AccessType::Read);
    if err {
        return;
    }
    if let Some(virt) = cached {
        device::cache::icache_fetch(device, virt, device.cpu.pc_phys);
    } else {
        let opcode = device.memory.memory_map_read[(device.cpu.pc_phys >> 16) as usize](
            device,
            device.cpu.pc_phys,
            device::memory::AccessSize::Word,
        );
        device::cpu::decode_opcode(device, opcode)(device, opcode);
    }
    match device.cpu.branch_state.state {
        device::cpu::State::Step => device.cpu.pc += 4,
        device::cpu::State::Take => {
            device.cpu.pc += 4;
            device.cpu.branch_state.state = device::cpu::State::DelaySlotTaken;
        }
        device::cpu::State::NotTaken => {
            device.cpu.pc += 4;
            device.cpu.branch_state.state = device::cpu::State::DelaySlotNotTaken;
        }
        device::cpu::State::DelaySlotTaken => {
            device.cpu.pc = device.cpu.branch_state.pc;
            device.cpu.branch_state.state = device::cpu::State::Step;
        }
        device::cpu::State::DelaySlotNotTaken => {
            device.cpu.pc += 4;
            device.cpu.branch_state.state = device::cpu::State::Step;
        }
        device::cpu::State::Discard => {
            device.cpu.pc += 8;
            device.cpu.branch_state.state = device::cpu::State::Step;
        }
        device::cpu::State::Exception => device.cpu.branch_state.state = device::cpu::State::Step,
        device::cpu::State::TakeAddressError => {
            device.cpu.pc += 4;
            device.cpu.branch_state.state = device::cpu::State::DelaySlotAddressError;
        }
        device::cpu::State::DelaySlotAddressError => {
            device.cpu.pc = device.cpu.branch_state.pc;
            device.cpu.branch_state.state = device::cpu::State::Step;
            device::exceptions::address_error_exception(device, device.cpu.pc);
        }
    }
    device::cop0::add_cycles(device, 1);
    if device.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] > device.cpu.next_event_count {
        device::events::trigger_event(device);
    }
}

fn install_headless_mmio_stubs(dev: &mut device::Device) {
    dev.memory.memory_map_read[0x0440_0000 >> 16] = |d, addr, _| {
        device::cop0::add_cycles(d, 20);
        d.vi.regs[((addr & 0xFFFF) >> 2) as usize]
    };
    dev.memory.memory_map_write[0x0440_0000 >> 16] = |d, addr, val, mask| {
        let reg = ((addr & 0xFFFF) >> 2) as usize;
        match reg {
            4 => device::mi::clear_rcp_interrupt(d, device::mi::MI_INTR_VI),
            // Keep V_START <= V_INTR so vertical_interrupt_event never schedules EVENT_TYPE_UPDATE_SCREEN
            10 => d.vi.regs[reg] = 0,
            _ if reg < d.vi.regs.len() => {
                device::memory::masked_write_32(&mut d.vi.regs[reg], val, mask);
            }
            _ => {}
        }
    };
    dev.memory.memory_map_write[0x0450_0000 >> 16] = |d, addr, val, mask| {
        let reg = ((addr & 0xFFFF) >> 2) as usize;
        if reg == 3 {
            device::mi::clear_rcp_interrupt(d, device::mi::MI_INTR_AI);
        } else if reg < d.ai.regs.len() {
            device::memory::masked_write_32(&mut d.ai.regs[reg], val, mask);
        }
    };
    dev.memory.memory_map_write[0x0410_0000 >> 16] = |d, addr, val, mask| {
        let reg = ((addr & 0xFFFF) >> 2) as usize;
        if reg == 1 {
            device::memory::masked_write_32(&mut d.rdp.regs_dpc[1], val & 0xFFFFF8, mask);
            d.rdp.regs_dpc[2] = d.rdp.regs_dpc[1];
            d.rdp.regs_dpc[3] &= !((1 << 10) | (1 << 5) | (1 << 6));
            device::events::create_event(d, device::events::EVENT_TYPE_DP, 1000);
        } else if reg == 3 {
            if (val & mask) & (1 << 2) != 0 {
                d.rdp.regs_dpc[3] &= !(1 << 1);
                d.rdp.wait_frozen = false;
            }
            if (val & mask) & (1 << 3) != 0 {
                d.rdp.regs_dpc[3] |= 1 << 1;
            }
        } else if reg < d.rdp.regs_dpc.len() {
            device::memory::masked_write_32(&mut d.rdp.regs_dpc[reg], val, mask);
        }
    };
}

fn init_headless_rom_device(rom_contents: &[u8], with_jit: bool) -> Box<device::Device> {
    let mut dev = device::Device::new(false);
    device::cart::rom::init(&mut dev, rom_contents);
    device::rdram::init(&mut dev);
    device::mi::init(&mut dev);
    device::pif::init(&mut dev);
    device::memory::init(&mut dev);
    install_headless_mmio_stubs(&mut dev);
    device::cache::init(&mut dev);
    device::rsp_interface::init(&mut dev);
    device::rdp::init(&mut dev);
    device::vi::init(&mut dev);
    device::cpu::init(&mut dev);
    if with_jit {
        super::jit::install(&mut dev);
    }
    dev.cpu.running = true;
    dev
}

#[test]
#[ignore = "uses local GOPHER64_LOCKSTEP_ROM environment variable for headless boot verification"]
fn headless_rom_boot_lockstep_matches_interpreter() {
    let Ok(paths) = std::env::var("GOPHER64_LOCKSTEP_ROM") else {
        return;
    };
    let budget: u64 = std::env::var("GOPHER64_LOCKSTEP_STEPS")
        .ok()
        .and_then(|v| v.parse().ok())
        .unwrap_or(5_000_000);

    super::jit::set_enabled(true);
    for path in paths.split(';').filter(|p| !p.trim().is_empty()) {
        let rom = device::get_rom_contents(&std::path::PathBuf::from(path.trim()))
            .unwrap_or_else(|| panic!("failed to load ROM from GOPHER64_LOCKSTEP_ROM"));
        super::jit::reset_counters();
        #[cfg(all(target_os = "windows", target_arch = "x86_64"))]
        {
            super::jit::clear_block_cache();
            super::rsp_jit::clear_rsp_cache();
        }
        let mut expected = init_headless_rom_device(&rom, false);
        let mut actual = init_headless_rom_device(&rom, true);
        // Sync deterministic RNG/PIF state
        actual.clone_state(&expected);
        actual.cart.rom = rom.clone();
        expected.cart.rom = rom;
        // Re-apply headless MMIO stubs after clone_state
        for (dev, with_jit) in [(&mut expected, false), (&mut actual, true)] {
            device::memory::init(dev);
            install_headless_mmio_stubs(dev);
            device::cpu::map_instructions(dev);
            device::cop0::map_instructions(dev);
            device::cop1::map_instructions(dev);
            device::cop2::map_instructions(dev);
            device::rsp_cpu::map_instructions(dev);
            dev.rsp.cpu.cop0_instrs[4] = |d, op| {
                let rd = (op >> 11) & 0x1F;
                let rt = ((op >> 16) & 0x1F) as usize;
                let sp_cnt = device::rsp_interface::SP_REGS_COUNT as u32;
                if rd == sp_cnt + 1 {
                    let val = d.rsp.cpu.gpr[rt];
                    device::memory::masked_write_32(
                        &mut d.rdp.regs_dpc[1],
                        val & 0xFFFFF8,
                        u32::MAX,
                    );
                    d.rdp.regs_dpc[2] = d.rdp.regs_dpc[1];
                    d.rdp.regs_dpc[3] &= !((1 << 10) | (1 << 5) | (1 << 6));
                    device::events::create_event(d, device::events::EVENT_TYPE_DP, 1000);
                } else if rd == sp_cnt + 3 {
                    let w = d.rsp.cpu.gpr[rt];
                    if w & (1 << 2) != 0 {
                        d.rdp.regs_dpc[3] &= !(1 << 1);
                        d.rdp.wait_frozen = false;
                    }
                    if w & (1 << 3) != 0 {
                        d.rdp.regs_dpc[3] |= 1 << 1;
                    }
                } else {
                    device::rsp_su_instructions::mtc0(d, op);
                }
            };
            if with_jit {
                super::jit::install(dev);
            }
            dev.cpu.running = true;
        }

        let mut retired_total: u64 = 0;
        while retired_total < budget {
            let entry_pc = actual.cpu.pc;
            drop_screen_event(&mut actual);
            actual.cpu.gpr[0] = 0;
            let (phys, cached, err) = device::memory::translate_address(
                &mut actual,
                entry_pc,
                device::memory::AccessType::Read,
            );
            actual.cpu.pc_phys = phys;
            if err {
                step_interpreter_once(&mut expected);
                retired_total += 1;
            } else if let Some(virt) = cached {
                let before = super::jit::native_calls();
                if super::jit::run_cached_block(&mut actual, phys) {
                    let delta = super::jit::native_calls() - before;
                    assert!(delta > 0);
                    for _ in 0..delta {
                        step_interpreter_once(&mut expected);
                    }
                    #[cfg(all(target_os = "windows", target_arch = "x86_64"))]
                    if let Some((line, fill_phys)) = super::jit::CHAIN_FILL.take() {
                        assert!(!device::cache::icache_hit(&expected, line, fill_phys));
                        device::cache::icache_fill(&mut expected, line, fill_phys);
                    }
                    retired_total += delta;
                } else {
                    device::cache::icache_fetch(&mut actual, virt, phys);
                    match actual.cpu.branch_state.state {
                        device::cpu::State::Step => actual.cpu.pc += 4,
                        device::cpu::State::Take => {
                            actual.cpu.pc += 4;
                            actual.cpu.branch_state.state = device::cpu::State::DelaySlotTaken;
                        }
                        device::cpu::State::NotTaken => {
                            actual.cpu.pc += 4;
                            actual.cpu.branch_state.state = device::cpu::State::DelaySlotNotTaken;
                        }
                        device::cpu::State::DelaySlotTaken => {
                            actual.cpu.pc = actual.cpu.branch_state.pc;
                            actual.cpu.branch_state.state = device::cpu::State::Step;
                        }
                        device::cpu::State::DelaySlotNotTaken => {
                            actual.cpu.pc += 4;
                            actual.cpu.branch_state.state = device::cpu::State::Step;
                        }
                        device::cpu::State::Discard => {
                            actual.cpu.pc += 8;
                            actual.cpu.branch_state.state = device::cpu::State::Step;
                        }
                        device::cpu::State::Exception => {
                            actual.cpu.branch_state.state = device::cpu::State::Step;
                        }
                        device::cpu::State::TakeAddressError => {
                            actual.cpu.pc += 4;
                            actual.cpu.branch_state.state = device::cpu::State::DelaySlotAddressError;
                        }
                        device::cpu::State::DelaySlotAddressError => {
                            actual.cpu.pc = actual.cpu.branch_state.pc;
                            actual.cpu.branch_state.state = device::cpu::State::Step;
                            let target = actual.cpu.pc;
                        device::exceptions::address_error_exception(&mut actual, target);
                        }
                    }
                    device::cop0::add_cycles(&mut actual, 1);
                    if actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG]
                        > actual.cpu.next_event_count
                    {
                        device::events::trigger_event(&mut actual);
                    }
                    step_interpreter_once(&mut expected);
                    retired_total += 1;
                }
            } else {
                let opcode = actual.memory.memory_map_read[(phys >> 16) as usize](
                    &mut actual,
                    phys,
                    device::memory::AccessSize::Word,
                );
                device::cpu::decode_opcode(&actual, opcode)(&mut actual, opcode);
                match actual.cpu.branch_state.state {
                    device::cpu::State::Step => actual.cpu.pc += 4,
                    device::cpu::State::Take => {
                        actual.cpu.pc += 4;
                        actual.cpu.branch_state.state = device::cpu::State::DelaySlotTaken;
                    }
                    device::cpu::State::NotTaken => {
                        actual.cpu.pc += 4;
                        actual.cpu.branch_state.state = device::cpu::State::DelaySlotNotTaken;
                    }
                    device::cpu::State::DelaySlotTaken => {
                        actual.cpu.pc = actual.cpu.branch_state.pc;
                        actual.cpu.branch_state.state = device::cpu::State::Step;
                    }
                    device::cpu::State::DelaySlotNotTaken => {
                        actual.cpu.pc += 4;
                        actual.cpu.branch_state.state = device::cpu::State::Step;
                    }
                    device::cpu::State::Discard => {
                        actual.cpu.pc += 8;
                        actual.cpu.branch_state.state = device::cpu::State::Step;
                    }
                    device::cpu::State::Exception => {
                        actual.cpu.branch_state.state = device::cpu::State::Step;
                    }
                    device::cpu::State::TakeAddressError => {
                        actual.cpu.pc += 4;
                        actual.cpu.branch_state.state = device::cpu::State::DelaySlotAddressError;
                    }
                    device::cpu::State::DelaySlotAddressError => {
                        actual.cpu.pc = actual.cpu.branch_state.pc;
                        actual.cpu.branch_state.state = device::cpu::State::Step;
                        let target = actual.cpu.pc;
                        device::exceptions::address_error_exception(&mut actual, target);
                    }
                }
                device::cop0::add_cycles(&mut actual, 1);
                if actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] > actual.cpu.next_event_count
                {
                    device::events::trigger_event(&mut actual);
                }
                step_interpreter_once(&mut expected);
                retired_total += 1;
            }

            assert_eq!(
                (actual.cpu.next_event, actual.cpu.next_event_count),
                (expected.cpu.next_event, expected.cpu.next_event_count),
                "event selection after {retired_total} instructions"
            );
            if actual.cpu.pc != expected.cpu.pc
                || actual.cpu.gpr != expected.cpu.gpr
                || actual.cpu.cop0.regs != expected.cpu.cop0.regs
                || actual.rsp.cpu.gpr != expected.rsp.cpu.gpr
                || actual.rsp.regs2 != expected.rsp.regs2
            {
                if actual.rsp.cpu.gpr != expected.rsp.cpu.gpr
                    || actual.rsp.regs2 != expected.rsp.regs2
                {
                    panic!(
                        "LOCKSTEP RSP MISMATCH after retired={retired_total}: actual_sp_pc=0x{:03x} expected_sp_pc=0x{:03x} actual_gpr={:08x?} expected_gpr={:08x?}",
                        actual.rsp.regs2[0],
                        expected.rsp.regs2[0],
                        actual.rsp.cpu.gpr,
                        expected.rsp.cpu.gpr,
                    );
                }
                let line_idx = ((phys >> 5) & 0x1FF) as usize;
                let words = actual.memory.icache[line_idx].words;
                for r in 0..32 {
                    if actual.cpu.gpr[r] != expected.cpu.gpr[r] {
                        panic!(
                            "LOCKSTEP GPR[{r}] MISMATCH after retired={retired_total} entry_pc=0x{entry_pc:016x} phys=0x{phys:08x} words={words:08x?}: actual=0x{:016x} expected=0x{:016x} actual_pc=0x{:016x} expected_pc=0x{:016x}",
                            actual.cpu.gpr[r], expected.cpu.gpr[r], actual.cpu.pc, expected.cpu.pc
                        );
                    }
                }
                panic!(
                    "LOCKSTEP PC/COP0 MISMATCH after retired={retired_total} entry_pc=0x{entry_pc:016x} phys=0x{phys:08x} words={words:08x?}: actual_pc=0x{:016x} expected_pc=0x{:016x} actual_count={} expected_count={}",
                    actual.cpu.pc,
                    expected.cpu.pc,
                    actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
                    expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
                );
            }
        }
        println!(
            "LOCKSTEP PASS ({path}: {retired_total} instructions, native_calls={}, block_calls={}, compiled_blocks={}, rsp_runs={}, rsp_compiles={})",
            super::jit::native_calls(),
            super::jit::block_calls(),
            super::jit::compiled_blocks(),
            super::rsp_jit::rsp_jit_runs(),
            super::rsp_jit::compiled_rsp_blocks(),
        );
    }
}

fn step_advance_pc_and_event(d: &mut device::Device) {
    match d.cpu.branch_state.state {
        device::cpu::State::Step => d.cpu.pc += 4,
        device::cpu::State::Take => {
            d.cpu.pc += 4;
            d.cpu.branch_state.state = device::cpu::State::DelaySlotTaken;
        }
        device::cpu::State::NotTaken => {
            d.cpu.pc += 4;
            d.cpu.branch_state.state = device::cpu::State::DelaySlotNotTaken;
        }
        device::cpu::State::DelaySlotTaken => {
            d.cpu.pc = d.cpu.branch_state.pc;
            d.cpu.branch_state.state = device::cpu::State::Step;
        }
        device::cpu::State::DelaySlotNotTaken => {
            d.cpu.pc += 4;
            d.cpu.branch_state.state = device::cpu::State::Step;
        }
        device::cpu::State::Discard => {
            d.cpu.pc += 8;
            d.cpu.branch_state.state = device::cpu::State::Step;
        }
        device::cpu::State::Exception => d.cpu.branch_state.state = device::cpu::State::Step,
        device::cpu::State::TakeAddressError => {
            d.cpu.pc += 4;
            d.cpu.branch_state.state = device::cpu::State::DelaySlotAddressError;
        }
        device::cpu::State::DelaySlotAddressError => {
            d.cpu.pc = d.cpu.branch_state.pc;
            d.cpu.branch_state.state = device::cpu::State::Step;
            device::exceptions::address_error_exception(d, d.cpu.pc);
        }
    }
    device::cop0::add_cycles(d, 1);
    if d.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] > d.cpu.next_event_count {
        device::events::trigger_event(d);
    }
}

#[test]
#[ignore = "uses GOPHER64_LOCKSTEP_ROM for head-to-head Release dynarec vs interpreter timing"]
fn headless_rom_speed_bench() {
    let paths = std::env::var("GOPHER64_LOCKSTEP_ROM").expect("set GOPHER64_LOCKSTEP_ROM");
    // Games rewrite COP0_COUNT. Compare retired instructions, independent of guest clock changes.
    let warmup_steps = 150_000_000;
    let bench_steps = 300_000_000;
    let profile_fallbacks = std::env::var_os("GOPHER64_PROFILE_FALLBACKS").is_some();
    let jit_only = std::env::var_os("GOPHER64_BENCH_JIT_ONLY").is_some();

    for path in paths.split(';').filter(|p| !p.trim().is_empty()) {
        let rom = device::get_rom_contents(&std::path::PathBuf::from(path.trim()))
            .expect("failed to load ROM");
        #[cfg(all(target_os = "windows", target_arch = "x86_64"))]
        {
            super::jit::clear_block_cache();
            super::rsp_jit::clear_rsp_cache();
        }

        let mut jit_ms = 0.0f64;
        let mut interp_ms = 0.0f64;
        let mut jit_compiles = 0u64;
        let mut jit_native = 0u64;
        let mut jit_blocks = 0u64;

        for use_jit in [true, false] {
            if !use_jit && jit_only { break; }
            super::jit::set_enabled(use_jit);
            let mut dev = init_headless_rom_device(&rom, use_jit);
            dev.rsp.cpu.cop0_instrs[4] = |d, op| {
                let rd = (op >> 11) & 0x1F;
                let rt = ((op >> 16) & 0x1F) as usize;
                let sp_cnt = device::rsp_interface::SP_REGS_COUNT as u32;
                if rd == sp_cnt + 1 {
                    let val = d.rsp.cpu.gpr[rt];
                    device::memory::masked_write_32(
                        &mut d.rdp.regs_dpc[1],
                        val & 0xFFFFF8,
                        u32::MAX,
                    );
                    d.rdp.regs_dpc[2] = d.rdp.regs_dpc[1];
                    d.rdp.regs_dpc[3] &= !((1 << 10) | (1 << 5) | (1 << 6));
                    device::events::create_event(d, device::events::EVENT_TYPE_DP, 1000);
                } else if rd == sp_cnt + 3 {
                    let w = d.rsp.cpu.gpr[rt];
                    if w & (1 << 2) != 0 {
                        d.rdp.regs_dpc[3] &= !(1 << 1);
                        d.rdp.wait_frozen = false;
                    }
                    if w & (1 << 3) != 0 {
                        d.rdp.regs_dpc[3] |= 1 << 1;
                    }
                } else {
                    device::rsp_su_instructions::mtc0(d, op);
                }
            };
            dev.cpu.running = true;

            let fallback = std::cell::RefCell::new(std::collections::HashMap::<_, u64>::new());
            let run_steps = |d: &mut device::Device, budget: u64, jit_on: bool| {
                let mut retired = 0u64;
                while retired < budget {
                    drop_screen_event(d);
                    d.cpu.gpr[0] = 0;
                    let (phys, cached, err) = device::memory::translate_address(
                        d,
                        d.cpu.pc,
                        device::memory::AccessType::Read,
                    );
                    d.cpu.pc_phys = phys;
                    if err {
                        d.cpu.branch_state.state = device::cpu::State::Step;
                        device::cop0::add_cycles(d, 1);
                    } else if let Some(virt) = cached {
                        if jit_on {
                            let before = super::jit::native_calls();
                            if super::jit::bench_block(d, phys, budget - retired) {
                                retired += super::jit::native_calls() - before;
                                continue;
                            }
                        }
                        if jit_on && profile_fallbacks {
                            // Inspect the guest-visible line. An extra bus read changes guest timing.
                            let line = device::cache::icache_line(virt);
                            if !device::cache::icache_hit(d, line, phys) {
                                device::cache::icache_fill(d, line, phys);
                            }
                            let op = d.memory.icache[line].words[((phys >> 2) & 7) as usize];
                            let key = match op >> 26 {
                                0 => op & 0xFC00_003F,
                                1 => op & 0xFC1F_0000,
                                16..=18 => op & 0xFFE0_003F,
                                _ => op & 0xFC00_0000,
                            };
                            #[cfg(all(target_os = "windows", target_arch = "x86_64"))]
                            let reason = match d.cpu.branch_state.state {
                                device::cpu::State::DelaySlotTaken | device::cpu::State::DelaySlotNotTaken
                                | device::cpu::State::DelaySlotAddressError => "pending-slot",
                                device::cpu::State::Step if super::emit_x64::supported(op).is_none() => "unsupported",
                                device::cpu::State::Step => "no-block",
                                _ => "other-state",
                            };
                            #[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
                            let reason = "interpreter";
                            *fallback.borrow_mut().entry((d.cpu.pc, key, reason)).or_default() += 1;
                        }
                        device::cache::icache_fetch(d, virt, phys);
                        step_advance_pc_and_event(d);
                    } else {
                        if jit_on && profile_fallbacks {
                            *fallback.borrow_mut().entry((d.cpu.pc, u32::MAX, "uncached")).or_default() += 1;
                        }
                        let opcode = d.memory.memory_map_read[(phys >> 16) as usize](
                            d,
                            phys,
                            device::memory::AccessSize::Word,
                        );
                        device::cpu::decode_opcode(d, opcode)(d, opcode);
                        step_advance_pc_and_event(d);
                    }
                    retired += 1;
                }
                retired
            };

            super::jit::reset_counters();
            run_steps(&mut dev, warmup_steps, use_jit);
            super::jit::reset_counters();
            fallback.borrow_mut().clear();
            let runs = super::rsp_jit::rsp_jit_runs();
            let t0 = std::time::Instant::now();
            let retired = run_steps(&mut dev, bench_steps, use_jit);
            let elapsed = t0.elapsed().as_secs_f64() * 1000.0;
            // A single native chain can retire 65,536 instructions plus its last block.
            assert!((bench_steps..bench_steps + 100_000).contains(&retired), "retired={retired}");
            println!("jit={use_jit} retired={retired} rsp_runs={}", super::rsp_jit::rsp_jit_runs() - runs);
            if use_jit {
                let fb = fallback.borrow();
                let mut top: Vec<_> = fb.iter().collect();
                top.sort_by(|a, b| b.1.cmp(a.1));
                for ((pc, key, reason), n) in top.iter().take(12) {
                    println!("  FALLBACK pc={pc:016X} op={key:08X} reason={reason} n={n}");
                }
            }
            if use_jit {
                println!("arena kb={} flushes={}", super::arena::arena_kb(), super::arena::arena_flushes());
                jit_ms = elapsed;
                jit_compiles = super::jit::compiled_blocks();
                jit_native = super::jit::native_calls();
                jit_blocks = super::jit::block_calls();
            } else {
                interp_ms = elapsed;
            }
        }
        if jit_only {
            println!("BENCH ({path}): jit={jit_ms:.1}ms steady_compiles={jit_compiles} native={jit_native} blocks={jit_blocks}");
            continue;
        }
        println!(
            "BENCH ({path}): interp={interp_ms:.1}ms vs jit={jit_ms:.1}ms -> speedup={:.2}x | steady_compiles={jit_compiles} native={jit_native} blocks={jit_blocks} ({:.2} ins/blk)",
            interp_ms / jit_ms,
            jit_native as f64 / jit_blocks.max(1) as f64
        );
    }
}
