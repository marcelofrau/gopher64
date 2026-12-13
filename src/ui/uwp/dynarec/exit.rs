use crate::device;
use std::sync::atomic::{AtomicU64, Ordering};

static DISPATCHES: AtomicU64 = AtomicU64::new(0);
static DISPATCH_PC: AtomicU64 = AtomicU64::new(u64::MAX);
const RESERVED_OPCODE: u32 = 31 << 26;

#[test]
fn unsupported_uncached_opcode_exits_to_original_interpreter() {
    assert_unsupported_dispatch_parity(0xA000_0000);
}

#[test]
fn unsupported_cached_opcode_exits_to_original_interpreter() {
    assert_unsupported_dispatch_parity(0x8000_0000);
}

#[test]
fn fetch_fault_redirects_before_original_dispatch_with_dynarec_installed() {
    let mut state = base_device();
    super::jit::install(&mut state);
    state.cpu.pc = 0;
    let count = state.cpu.cop0.regs[device::cop0::COP0_COUNT_REG];
    state.cpu.running = true;
    // The first translation fault enters the exception vector. Stop there by replacing all
    // possible first-opcode handlers with a sentinel, and verify no handler was dispatched.
    DISPATCHES.store(0, Ordering::Relaxed);
    let stop = |state: &mut device::Device, _| {
        DISPATCHES.fetch_add(1, Ordering::Relaxed);
        DISPATCH_PC.store(state.cpu.pc & 0xFFFF_FFFF, Ordering::Relaxed);
        state.cpu.running = false;
    };
    state
        .cpu
        .instrs
        .iter_mut()
        .for_each(|handler| *handler = stop);
    state
        .cpu
        .special_instrs
        .iter_mut()
        .for_each(|handler| *handler = stop);
    state
        .cpu
        .regimm_instrs
        .iter_mut()
        .for_each(|handler| *handler = stop);
    device::cpu::run(&mut state);

    assert_eq!(DISPATCHES.load(Ordering::Relaxed), 1);
    assert_eq!(DISPATCH_PC.load(Ordering::Relaxed), 0x8000_0180);
    assert_eq!(
        state.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] - count,
        51 // 2 fault cycles + 49 cycles to fetch the exception-vector instruction
    );
    assert_eq!(state.cpu.pc & 0xFFFF_FFFF, 0x8000_0180);
}

#[test]
fn event_at_exact_count_waits_for_strictly_greater() {
    let mut state = base_device();
    state.cpu.pc = 0xA000_0000;
    let ori: u32 = (13 << 26) | 1;
    state.rdram.mem[0..4].copy_from_slice(&ori.to_ne_bytes());
    device::events::create_event_at(&mut state, device::events::EVENT_TYPE_COMPARE, 33);
    install_stop_after_ori(&mut state);

    device::cpu::run(&mut state);

    assert!(state.cpu.events[device::events::EVENT_TYPE_COMPARE].enabled);
    assert_eq!(
        state.cpu.cop0.regs[device::cop0::COP0_CAUSE_REG] & device::cop0::COP0_CAUSE_IP7,
        0
    );
}

#[test]
fn one_ori_retirement_triggers_event_past_deadline() {
    let mut state = base_device();
    state.cpu.pc = 0xA000_0000;
    state.cpu.gpr[1] = 3;
    let ori: u32 = (13 << 26) | (1 << 21) | (2 << 16) | 7;
    state.rdram.mem[0..4].copy_from_slice(&ori.to_ne_bytes());
    device::events::create_event_at(&mut state, device::events::EVENT_TYPE_COMPARE, 32);
    install_stop_after_ori(&mut state);

    device::cpu::run(&mut state);

    assert_eq!(state.cpu.gpr[2], 7);
    assert_eq!(
        state.cpu.events[device::events::EVENT_TYPE_COMPARE].count,
        32 + u32::MAX as u64
    );
    assert_eq!(
        state.cpu.cop0.regs[device::cop0::COP0_CAUSE_REG] & device::cop0::COP0_CAUSE_IP7,
        device::cop0::COP0_CAUSE_IP7
    );
}

fn assert_unsupported_dispatch_parity(pc: u64) {
    let initial = base_device();
    let mut expected = device::Device::new(false);
    let mut actual = device::Device::new(false);
    expected.clone_state(&initial);
    actual.clone_state(&initial);
    expected.cpu.pc = pc;
    actual.cpu.pc = pc;
    expected.rdram.mem[0..4].copy_from_slice(&RESERVED_OPCODE.to_ne_bytes());
    actual.rdram.mem[0..4].copy_from_slice(&RESERVED_OPCODE.to_ne_bytes());
    install_stop_after_reserved(&mut expected);
    install_stop_after_reserved(&mut actual);
    super::jit::install(&mut actual);

    device::cpu::run(&mut expected);
    device::cpu::run(&mut actual);

    assert_eq!(
        postcard::to_stdvec(&expected).unwrap(),
        postcard::to_stdvec(&actual).unwrap()
    );
}

fn base_device() -> Box<device::Device> {
    let mut state = device::Device::new(false);
    device::memory::init(&mut state);
    device::cpu::map_instructions(&mut state);
    device::rdram::init(&mut state);
    state.cpu.next_event_count = u64::MAX;
    state
}

fn install_stop_after_reserved(device: &mut device::Device) {
    device.cpu.instrs[31] = |state, opcode| {
        device::cop0::reserved(state, opcode);
        state.cpu.running = false;
    };
}

fn install_stop_after_ori(device: &mut device::Device) {
    device.cpu.instrs[13] = |state, opcode| {
        device::cpu_instructions::ori(state, opcode);
        state.cpu.running = false;
    };
}
