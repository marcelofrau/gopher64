// UWP-PORT: VR4300 x86_64 dynarec unit and differential parity tests. (D-23, D-26, D-27, D-28)

use super::emit_x64::supported;
use super::jit::*;
use crate::device;

static TEST_LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());

const ORI_R2_R1_00A5: u32 = (13 << 26) | (1 << 21) | (2 << 16) | 0x00A5;

fn block_device(opcodes: &[u32]) -> Box<device::Device> {
    let mut state = device::Device::new(false);
    device::memory::init(&mut state);
    device::cache::init(&mut state);
    device::rdram::init(&mut state);
    device::cpu::map_instructions(&mut state);
    device::cop0::init(&mut state);
    device::cop1::init(&mut state);
    install(&mut state);
    state.cpu.pc = 0x8000_0000;
    state.cpu.pc_phys = 0;
    state.cpu.next_event_count = u64::MAX;
    state.cpu.gpr[1] = 1;
    for (index, opcode) in opcodes.iter().enumerate() {
        state.rdram.mem[index * 4..index * 4 + 4].copy_from_slice(&opcode.to_ne_bytes());
    }
    state
}

fn run_interpreter_prefix(device: &mut device::Device, opcodes: &[u32]) {
    for (index, opcode) in opcodes.iter().copied().enumerate() {
        device.cpu.pc_phys = index as u64 * 4;
        device.cpu.gpr[0] = 0;
        device::cpu::decode_opcode(device, opcode)(device, opcode);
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
            device::cpu::State::Exception => {
                device.cpu.branch_state.state = device::cpu::State::Step;
            }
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
    }
}

#[test]
fn native_ori_matches_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    let mut expected = device::Device::new(false);
    let mut actual = device::Device::new(false);
    expected.cpu.gpr[1] = 0x1234_0000;
    actual.cpu.gpr[1] = 0x1234_0000;

    device::cpu_instructions::ori(&mut expected, ORI_R2_R1_00A5);
    ori(&mut actual, ORI_R2_R1_00A5);

    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    assert_eq!(native_calls(), 1);
    assert_eq!(fallback_calls(), 0);
}

#[test]
fn native_ori_handles_source_target_and_full_immediate() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    let opcode = (13 << 26) | (4 << 21) | (4 << 16) | 0xFFFF;
    let mut expected = device::Device::new(false);
    let mut actual = device::Device::new(false);
    expected.cpu.gpr[4] = 0xFFFF_FFFF_1234_0000;
    actual.cpu.gpr[4] = expected.cpu.gpr[4];

    device::cpu_instructions::ori(&mut expected, opcode);
    ori(&mut actual, opcode);

    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    assert_eq!(native_calls(), 1);
}

#[test]
fn zero_destination_is_cleared_before_following_instruction() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    let first: u32 = (13 << 26) | (1 << 21) | 0x00A5;
    let second: u32 = (9 << 26) | (3 << 16) | 5;
    let mut state = device::Device::new(false);
    device::memory::init(&mut state);
    device::rdram::init(&mut state);
    device::cpu::map_instructions(&mut state);
    device::cop0::map_instructions(&mut state);
    install(&mut state);
    state.cpu.pc = 0xA000_0000;
    state.cpu.gpr[0] = 99;
    state.cpu.gpr[1] = 0x55;
    state.rdram.mem[0..4].copy_from_slice(&first.to_ne_bytes());
    state.rdram.mem[4..8].copy_from_slice(&second.to_ne_bytes());
    state.cpu.instrs[9] = |device, opcode| {
        device::cpu_instructions::addiu(device, opcode);
        device.cpu.running = false;
    };

    device::cpu::run(&mut state);

    assert_eq!(state.cpu.gpr[0], 0);
    assert_eq!(state.cpu.gpr[3], 5);
    assert_eq!(native_calls(), 1);
    assert_eq!(fallback_calls(), 0);
}

#[test]
fn native_sll_matches_interpreter_for_shift_edges() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    for opcode in [
        (1 << 16) | (2 << 11),
        (1 << 16) | (2 << 11) | (31 << 6),
        1 << 16,
    ] {
        let mut expected = device::Device::new(false);
        let mut actual = device::Device::new(false);
        expected.cpu.gpr[1] = 0x8000_0001;
        actual.cpu.gpr[1] = expected.cpu.gpr[1];
        device::cpu_instructions::sll(&mut expected, opcode);
        sll(&mut actual, opcode);
        assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    }
    assert_eq!(native_calls(), 3);
    assert_eq!(fallback_calls(), 0);
}

#[test]
fn cached_alu_block_matches_interpreter_state() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    let opcodes = [
        (9 << 26) | (1 << 21) | (2 << 16) | 1,
        (13 << 26) | (2 << 21) | (3 << 16) | 0x80,
        (3 << 16) | (4 << 11) | (2 << 6),
        (4 << 21) | (2 << 16) | (5 << 11) | 33,
        (16 << 26) | (16 << 21) | (6 << 16), // eret stops block
    ];
    let initial = block_device(&opcodes);
    let mut expected = device::Device::new(false);
    let mut actual = device::Device::new(false);
    expected.clone_state(&initial);
    actual.clone_state(&initial);
    device::cpu::map_instructions(&mut expected);
    device::cop0::map_instructions(&mut expected);
    device::cop1::map_instructions(&mut expected);
    let line = ((expected.cpu.pc_phys >> 5) & 0x1FF) as usize;
    device::cache::icache_fill(&mut expected, line, 0);
    run_interpreter_prefix(&mut expected, &opcodes[..4]);

    assert!(opcodes[..4].iter().all(|opcode| is_supported_alu(*opcode)));
    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(&actual.memory.icache[0].words[..5], &opcodes);
    assert_eq!(native_calls(), 4, "all four ALU instructions must execute");
    assert_eq!(actual.cpu.pc, expected.cpu.pc);
    assert_eq!(actual.cpu.pc_phys, expected.cpu.pc_phys);
    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    assert_eq!(
        actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
        expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG]
    );
    assert_eq!(
        postcard::to_stdvec(&actual.memory).unwrap(),
        postcard::to_stdvec(&expected.memory).unwrap()
    );
    assert_eq!(
        postcard::to_stdvec(&actual).unwrap(),
        postcard::to_stdvec(&expected).unwrap()
    );
}

#[test]
fn cached_block_stops_on_due_event_after_each_instruction() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    let opcodes = [
        (9 << 26) | (1 << 21) | (2 << 16) | 1,
        (9 << 26) | (2 << 21) | (3 << 16) | 1,
        (9 << 26) | (3 << 21) | (4 << 16) | 1,
        (15 << 26) | (5 << 16),
        0,
    ];
    let mut state = block_device(&opcodes);
    device::cache::icache_fill(&mut state, 0, 0);
    let deadline = state.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] + 1;
    device::events::create_event_at(&mut state, device::events::EVENT_TYPE_COMPARE, deadline);

    assert!(run_cached_block(&mut state, 0));
    assert_eq!(state.cpu.pc, 0x8000_0008);
    assert_eq!(state.cpu.gpr[3], 3);
    assert_eq!(native_calls(), 2);
    assert_eq!(
        state.cpu.cop0.regs[device::cop0::COP0_CAUSE_REG] & device::cop0::COP0_CAUSE_IP7,
        device::cop0::COP0_CAUSE_IP7
    );
}

#[test]
fn block_nor_and_sm64_boot_reproducer_matches_interpreter() {
    // Regression test for the exact SM64 boot black-screen bug at 0x80279600:
    // 0x01606027 = nor $t4, $t3, $zero (previously emitted 0x49 F7 D0 `not r8` instead of 0x48 F7 D0 `not rax`).
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    let opcodes = [
        0x0004_7880, // sll $t7, $a0, 2
        0x0160_6027, // nor $t4, $t3, $zero
        0x01e8_7021, // addu $t6, $t7, $t0
        0x014c_6824, // and $t5, $t2, $t4
        (16 << 26) | (16 << 21),
    ];
    let initial = block_device(&opcodes);
    let mut actual = device::Device::new(false);
    let mut expected = device::Device::new(false);
    actual.clone_state(&initial);
    expected.clone_state(&initial);
    for dev in [&mut actual, &mut expected] {
        dev.cpu.gpr[4] = 2; // $a0
        dev.cpu.gpr[8] = 0xFFFF_FFFF_8020_0000; // $t0
        dev.cpu.gpr[10] = 0xFF; // $t2
        dev.cpu.gpr[11] = 3; // $t3
    }
    device::cache::icache_fill(&mut expected, 0, 0);
    device::cpu::map_instructions(&mut expected);
    run_interpreter_prefix(&mut expected, &opcodes[..4]);

    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(actual.cpu.gpr[12], !3u64);
    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
}

#[test]
fn block_addiu_64bit_sign_boundary_matches_interpreter() {
    // Upstream addiu computes se32((gpr[rs] as i32).wrapping_add(imm)) and addi traps on overflow;
    // the block must match the interpreter across the 32-bit sign boundary.
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    let opcodes = [
        (15 << 26) | (1 << 16) | 0x8000, // lui r1, 0x8000 -> 0xFFFF_FFFF_8000_0000
        (9 << 26) | (1 << 21) | (2 << 16) | 0xFF00, // addiu r2, r1, -0x100 -> 0xFFFF_FFFF_7FFF_FF00
        (8 << 26) | (3 << 21) | (4 << 16) | 0x0001, // addi r4, r3, 1 (r3 = 0x7FFF_FFFF -> 0x0000_0000_8000_0000)
        (10 << 26) | (2 << 21) | (5 << 16),         // slti r5, r2, 0 (must be 1!)
        (10 << 26) | (4 << 21) | (6 << 16),         // slti r6, r4, 0 (must be 0!)
        (16 << 26) | (16 << 21),
    ];
    let initial = block_device(&opcodes);
    let mut actual = device::Device::new(false);
    let mut expected = device::Device::new(false);
    actual.clone_state(&initial);
    expected.clone_state(&initial);
    actual.cpu.gpr[3] = 0x7FFF_FFFF;
    expected.cpu.gpr[3] = 0x7FFF_FFFF;
    device::cache::icache_fill(&mut expected, 0, 0);
    device::cpu::map_instructions(&mut expected);
    run_interpreter_prefix(&mut expected, &opcodes[..5]);

    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    assert_eq!(actual.cpu.gpr[2], 0x7FFF_FF00);
}

#[test]
fn block_expanded_alu_shifts_and_muldiv_match_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();

    let batches: &[[u32; 8]] = &[
        // Immediate logic & compares
        [
            (9 << 26) | (1 << 16) | 0xfffe,
            (12 << 26) | (1 << 21) | (2 << 16) | 0x8000,
            (14 << 26) | (2 << 21) | (3 << 16) | 0xffff,
            (13 << 26) | (3 << 21) | (4 << 16) | 0x8000,
            (15 << 26) | (7 << 16) | 0x8000,
            (10 << 26) | (1 << 21) | (5 << 16) | 0xffff,
            (11 << 26) | (1 << 21) | (6 << 16) | 0xffff,
            (16 << 26) | (16 << 21),
        ],
        // Constant & variable 32/64-bit shifts + slt/sltu
        [
            (7 << 16) | (8 << 11) | (4 << 6) | 2,     // srl r8, r7, 4
            (7 << 16) | (9 << 11) | (4 << 6) | 3,     // sra r9, r7, 4
            (1 << 21) | (7 << 16) | (10 << 11) | 7,   // srav r10, r7, r1 (with bit 5 set in r1)
            (7 << 16) | (11 << 11) | (5 << 6) | 60,   // dsll32 r11, r7, 5
            (11 << 16) | (12 << 11) | (5 << 6) | 63,  // dsra32 r12, r11, 5
            (12 << 21) | (8 << 16) | (13 << 11) | 42, // slt r13, r12, r8
            (12 << 21) | (8 << 16) | (14 << 11) | 43, // sltu r14, r12, r8
            (16 << 26) | (16 << 21),
        ],
        // Multiply/divide + HI/LO + 64-bit daddu/dsubu
        [
            (1 << 21) | (2 << 16) | 24,                    // mult r1, r2
            (15 << 11) | 18,                               // mflo r15
            (16 << 11) | 16,                               // mfhi r16
            (25 << 26) | (15 << 21) | (17 << 16) | 0xFF80, // daddiu r17, r15, -128
            (17 << 21) | (16 << 16) | (18 << 11) | 45,     // daddu r18, r17, r16
            (18 << 21) | (1 << 16) | (19 << 11) | 47,      // dsubu r19, r18, r1
            (19 << 21) | 17,                               // mthi r19
            (16 << 26) | (16 << 21),
        ],
    ];

    for batch in batches {
        clear_block_cache();
        let initial = block_device(batch);
        let mut actual = device::Device::new(false);
        let mut expected = device::Device::new(false);
        actual.clone_state(&initial);
        expected.clone_state(&initial);
        for dev in [&mut actual, &mut expected] {
            dev.cpu.gpr[1] = 0xFFFF_FFFF_8000_0025; // bit 5 set to test srav & 31 mask
            dev.cpu.gpr[2] = 0x0000_0000_0001_2345;
            dev.cpu.gpr[7] = 0x1234_5678_9ABC_DEF0;
        }
        device::cache::icache_fill(&mut expected, 0, 0);
        device::cpu::map_instructions(&mut expected);
        run_interpreter_prefix(&mut expected, &batch[..7]);

        assert!(run_cached_block(&mut actual, 0));
        assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
        assert_eq!(actual.cpu.lo, expected.cpu.lo);
        assert_eq!(actual.cpu.hi, expected.cpu.hi);
        assert_eq!(
            actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
            expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG]
        );
    }
}

#[test]
fn block_memory_load_store_matches_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    let opcodes = [
        (15 << 26) | (1 << 16) | 0x8000,
        (13 << 26) | (1 << 21) | (1 << 16) | 0x0100,
        (43 << 26) | (1 << 21) | (2 << 16),     // sw
        (32 << 26) | (1 << 21) | (3 << 16) | 1, // lb
        (37 << 26) | (1 << 21) | (4 << 16) | 2, // lhu
        (35 << 26) | (1 << 21) | (5 << 16),     // lw
        (16 << 26) | (16 << 21),
    ];
    let initial = block_device(&opcodes);
    let mut actual = device::Device::new(false);
    let mut expected = device::Device::new(false);
    actual.clone_state(&initial);
    expected.clone_state(&initial);
    actual.cpu.gpr[2] = 0x89ab_cdef_8182_8384;
    expected.cpu.gpr[2] = actual.cpu.gpr[2];

    device::cache::icache_fill(&mut expected, 0, 0);
    device::cpu::map_instructions(&mut expected);
    run_interpreter_prefix(&mut expected, &opcodes[..6]);
    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(native_calls(), 6);

    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    assert_eq!(actual.cpu.pc, expected.cpu.pc);
    assert_eq!(actual.cpu.pc_phys, expected.cpu.pc_phys);
    assert!(actual.cpu.branch_state.state == expected.cpu.branch_state.state);
    assert_eq!(
        actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
        expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG]
    );
    assert_eq!(
        postcard::to_stdvec(&actual.memory).unwrap(),
        postcard::to_stdvec(&expected.memory).unwrap()
    );
}

#[test]
#[ignore = "Release capacity test with 72k distinct native blocks"]
fn block_cache_pressure() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    clear_block_cache();
    let words = [0x24210001, 0x8c220000, 0x304300ff, 0x00612021, 0x24850001, 0x10a00001, 0, 0];
    for pass in 0..2 {
        reset_counters();
        let start = std::time::Instant::now();
        for i in 0..72_000u64 {
            let phys = i * 32;
            assert!(cached_block_for_test(0xffff_ffff_8000_0000 + phys, phys, 0, words).is_some());
        }
        println!("cache pass={pass} compiles={} elapsed={:?}", compiled_blocks(), start.elapsed());
        if pass == 0 { assert_eq!(compiled_blocks(), 72_000); }
        if pass == 1 {
            let old = std::env::var_os("GOPHER64_OLD_BLOCK_LIMIT").is_some();
            assert_eq!(compiled_blocks(), if old { 72_000 } else { 0 });
        }
    }
    clear_block_cache();
}

#[test]
#[ignore = "Release code-byte capacity test; set GOPHER64_ARENA_MB to compare sizes"]
fn code_arena_pressure() {
    use super::arena::{arena_flushes, arena_kb};
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    clear_block_cache();
    // Load/store-heavy lines approximate the 1.7-1.8 KiB per entry seen in GoldenEye and Perfect Dark.
    let words = [0x8c220000, 0xac220004, 0x8c230008, 0xac23000c, 0x8c240010, 0x24210001, 0x10a00001, 0];
    for pass in 0..3 {
        reset_counters();
        let flushes = arena_flushes();
        let mut max = std::time::Duration::ZERO;
        let start = std::time::Instant::now();
        for i in 0..90_000u64 {
            let phys = i * 32;
            let call = std::time::Instant::now();
            assert!(cached_block_for_test(0xffff_ffff_8000_0000 + phys, phys, 0, words).is_some());
            max = max.max(call.elapsed());
        }
        println!(
            "arena pass={pass} compiles={} flushes={} kb={} elapsed={:?} max_call={max:?}",
            compiled_blocks(),
            arena_flushes() - flushes,
            arena_kb(),
            start.elapsed()
        );
    }
    clear_block_cache();
}

#[test]
fn block_cache_keeps_virtual_aliases_separate() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    reset_counters();
    clear_block_cache();
    let mut words = [0; 8];
    words[0] = (9 << 26) | (1 << 16) | 1;
    words[1] = (13 << 26) | (1 << 21) | (2 << 16) | 2;
    words[2] = (16 << 26) | (16 << 21);

    assert!(cached_block_for_test(0x8000_0000, 0, 0, words).is_some());
    assert!(cached_block_for_test(0x9000_0000, 0, 0, words).is_some());
    assert_eq!(compiled_blocks(), 2);
}

#[test]
fn block_cop0_and_cop1_helpers_match_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    let opcodes = [
        (16 << 26) | (2 << 16) | ((device::cop0::COP0_COUNT_REG as u32) << 11), // mfc0 r2, Count
        (17 << 26) | (4 << 21) | (2 << 16),                                     // mtc1 r2, f0
        (17 << 26) | (3 << 16),                                                 // mfc1 r3, f0
        (9 << 26) | (3 << 21) | (4 << 16) | 1,
        (16 << 26) | (16 << 21),
    ];
    let initial = block_device(&opcodes);
    let mut actual = device::Device::new(false);
    let mut expected = device::Device::new(false);
    actual.clone_state(&initial);
    expected.clone_state(&initial);
    for dev in [&mut actual, &mut expected] {
        dev.cpu.cop0.regs[device::cop0::COP0_STATUS_REG] |= device::cop0::COP0_STATUS_CU1;
        dev.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] = 10;
        dev.cpu.next_event_count = u64::MAX;
        device::cpu::map_instructions(dev);
        device::cop0::map_instructions(dev);
        device::cop1::map_instructions(dev);
    }
    install(&mut actual);
    device::cache::icache_fill(&mut expected, 0, 0);
    run_interpreter_prefix(&mut expected, &opcodes[..4]);

    assert!(opcodes[..4].iter().all(|op| supported(*op).is_some()));
    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(native_calls(), 4);
    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
}

#[test]
fn block_cop1_unusable_exception_matches_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    clear_block_cache();
    let opcodes = [
        (9 << 26) | (1 << 16) | 5,
        (17 << 26) | (2 << 16), // mfc1 with CU1 = 0 -> CopUnusable exception!
        (9 << 26) | (3 << 16) | 9, // must NOT execute
        (16 << 26) | (16 << 21),
    ];
    let initial = block_device(&opcodes);
    let mut actual = device::Device::new(false);
    let mut expected = device::Device::new(false);
    actual.clone_state(&initial);
    expected.clone_state(&initial);
    for dev in [&mut actual, &mut expected] {
        dev.cpu.cop0.regs[device::cop0::COP0_STATUS_REG] &= !device::cop0::COP0_STATUS_CU1;
        device::cpu::map_instructions(dev);
        device::cop0::map_instructions(dev);
        device::cop1::map_instructions(dev);
    }
    install(&mut actual);
    device::cache::icache_fill(&mut expected, 0, 0);
    run_interpreter_prefix(&mut expected, &opcodes[..2]);

    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(actual.cpu.pc, expected.cpu.pc);
    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    assert_eq!(actual.cpu.cop0.regs, expected.cpu.cop0.regs);
}

#[test]
fn block_resets_gpr0_after_load_before_next_instruction() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    let opcodes = [
        (15 << 26) | (1 << 16) | 0x8000,
        (13 << 26) | (1 << 21) | (1 << 16) | 0x0100,
        (35 << 26) | (1 << 21),    // lw r0, 0(r1)
        (9 << 26) | (3 << 16) | 9, // addiu r3, r0, 9
        (16 << 26) | (16 << 21),
    ];
    let initial = block_device(&opcodes);
    let mut actual = device::Device::new(false);
    actual.clone_state(&initial);
    actual.cpu.next_event_count = u64::MAX;
    actual.rdram.mem[0x100..0x104].copy_from_slice(&0x1234_5678u32.to_ne_bytes());

    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(actual.cpu.gpr[0], 0);
    assert_eq!(native_calls(), 4);
    assert_eq!(actual.cpu.gpr[3], 9);
}

#[test]
fn os_helpers_stop_on_eret_and_addi_overflow() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    for (words, retired) in [
        ([0x42000008, 0x42000001, 0x20220001, 0x42000018, 0x24030042], 4),
        ([0x3c017fff, 0x3421ffff, 0x20220001, 0x24030042, 0], 3),
        ([0x3c017fff, 0x3421ffff, 0x10000001, 0x20200001, 0x24030042], 4),
    ] {
        clear_block_cache();
        let mut actual = block_device(&words);
        let mut expected = block_device(&words);
        for d in [&mut actual, &mut expected] {
            d.cpu.cop0.regs[device::cop0::COP0_STATUS_REG] = if words[0] == 0x42000008 {
                device::cop0::COP0_STATUS_EXL
            } else { 0 };
            d.cpu.cop0.regs[device::cop0::COP0_EPC_REG] = 0x8000_1000;
            d.cpu.llbit = true;
        }
        device::cpu::map_instructions(&mut expected);
        device::cache::icache_fill(&mut expected, 0, 0);
        run_interpreter_prefix(&mut expected, &words[..retired]);
        reset_counters();
        assert!(run_cached_block(&mut actual, 0));
        assert_eq!(native_calls(), retired as u64);
        assert_eq!(actual.cpu.pc, expected.cpu.pc);
        assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
        assert_eq!(actual.cpu.llbit, expected.cpu.llbit);
        assert_eq!(actual.cpu.cop0.regs, expected.cpu.cop0.regs);
    }
}

#[test]
fn block_memory_fault_keeps_exception_pc_and_cycles() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    clear_block_cache();
    let opcodes = [
        (15 << 26) | (1 << 16) | 0xC123,
        (13 << 26) | (1 << 21) | (1 << 16) | 1,
        (35 << 26) | (1 << 21) | (2 << 16),
        (16 << 26) | (16 << 21),
    ];
    let initial = block_device(&opcodes);
    let mut actual = device::Device::new(false);
    let mut expected = device::Device::new(false);
    actual.clone_state(&initial);
    expected.clone_state(&initial);
    device::cache::icache_fill(&mut expected, 0, 0);
    device::cpu::map_instructions(&mut expected);
    run_interpreter_prefix(&mut expected, &opcodes[..3]);

    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(actual.cpu.pc, expected.cpu.pc);
    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    assert!(actual.cpu.branch_state.state == expected.cpu.branch_state.state);
    assert_eq!(
        actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
        expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG]
    );
}

#[test]
fn block_branch_family_and_branch_likely_match_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    let cases: &[(u32, u64, u64, usize)] = &[
        ((2 << 26) | 8, 1, 1, 3),                                 // j
        ((3 << 26) | 8, 1, 1, 3),                                 // jal
        ((4 << 26) | (1 << 21) | (2 << 16) | 3, 7, 7, 3),         // beq taken
        ((4 << 26) | (1 << 21) | (2 << 16) | 3, 7, 8, 3),         // beq not taken
        ((5 << 26) | (1 << 21) | (2 << 16) | 3, 7, 8, 3),         // bne taken
        ((5 << 26) | (1 << 21) | (2 << 16) | 3, 7, 7, 3),         // bne not taken
        ((6 << 26) | (1 << 21) | 3, 0, 0, 3),                     // blez taken
        ((7 << 26) | (1 << 21) | 3, 5, 0, 3),                     // bgtz taken
        ((1 << 26) | (1 << 21) | (1 << 16) | 3, 0, 0, 3),         // bgez taken
        ((1 << 26) | (1 << 21) | (17 << 16) | 3, 0, 0, 3),        // bgezal taken
        ((20 << 26) | (1 << 21) | (2 << 16) | 3, 7, 7, 3),        // beql taken (executes delay)
        ((20 << 26) | (1 << 21) | (2 << 16) | 3, 7, 8, 2), // beql untaken (Discard skips delay!)
        (0x5460_002d, 0, 0, 2), // Cruis'n USA: bnel r3, zero, +45
        (0x0422_0003, u64::MAX, 0, 3), // bltzl taken
        (0x0422_0003, 0, 0, 2),        // bltzl annulled
        (0x0423_0003, 0, 0, 3),        // bgezl taken
        (0x0423_0003, u64::MAX, 0, 2), // bgezl annulled
        ((21 << 26) | (1 << 21) | (2 << 16) | 3, 1 << 32, 0, 3), // compare all 64 bits
        ((1 << 26) | (1 << 21) | (19 << 16) | 3, u64::MAX, 0, 2), // bgezall untaken (writes r31 + Discard!)
        ((1 << 21) | 8, 0x8000_0020, 1, 3),                       // jr
        ((1 << 21) | (31 << 11) | 9, 0x8000_0020, 1, 3),          // jalr
    ];
    for (branch, r1, r2, interp_steps) in cases {
        reset_counters();
        clear_block_cache();
        let opcodes = [
            0,
            *branch,
            (9 << 26) | (3 << 16) | 9, // delay slot: addiu r3, r0, 9
            (16 << 26) | (16 << 21),
            0,
        ];
        let initial = block_device(&opcodes);
        let mut actual = device::Device::new(false);
        let mut expected = device::Device::new(false);
        actual.clone_state(&initial);
        expected.clone_state(&initial);
        for state in [&mut actual, &mut expected] {
            state.cpu.gpr[1] = *r1;
            state.cpu.gpr[2] = *r2;
            device::cpu::map_instructions(state);
            device::cop0::map_instructions(state);
        }
        install(&mut actual);
        device::cache::icache_fill(&mut expected, 0, 0);
        run_interpreter_prefix(&mut expected, &opcodes[..*interp_steps]);

        assert!(run_cached_block(&mut actual, 0));
        assert_eq!(actual.cpu.pc, expected.cpu.pc, "branch {branch:#010x}");
        assert_eq!(actual.cpu.gpr, expected.cpu.gpr, "branch {branch:#010x}");
        assert!(actual.cpu.branch_state.state == expected.cpu.branch_state.state);
        assert_eq!(
            actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
            expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG]
        );
    }
}

#[test]
fn linked_bnel_annuls_store_and_stops_for_due_event() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    clear_block_cache();
    // The fallthrough must contain at least two compilable instructions to link.
    let mut dev = block_device(&[0x5460_002d, 0xac01_0000, 0x2402_0009, 0, 13]);
    dev.cpu.running = true;
    for round in 0..3 {
        dev.cpu.pc = 0x8000_0000;
        dev.cpu.gpr[2] = 0;
        reset_counters();
        if round == 2 {
            let now = dev.cpu.cop0.regs[device::cop0::COP0_COUNT_REG];
            // Enable the timer interrupt so that servicing the event redirects execution.
            dev.cpu.cop0.regs[device::cop0::COP0_STATUS_REG] = 0x8001;
            device::events::create_event_at(&mut dev, device::events::EVENT_TYPE_COMPARE, now);
        }
        assert!(run_cached_block(&mut dev, 0));
        if round == 2 {
            assert_eq!(dev.cpu.cop0.regs[device::cop0::COP0_EPC_REG] as u32, 0x8000_0008);
        }
        assert!(!dev.memory.dcache[0].dirty);
        assert_eq!(dev.cpu.gpr[2], if round == 2 { 0 } else { 9 });
        assert_eq!(native_calls(), if round == 2 { 1 } else { 3 });
    }
}

#[test]
fn block_branch_at_icache_line_end_defers_delay_slot_cleanly() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    let mut opcodes = [0u32; 8];
    opcodes[6] = (9 << 26) | (1 << 16) | 7;
    opcodes[7] = (4 << 26) | (1 << 21) | (1 << 16) | 4; // beq at word 7 (end of icache line)
    let mut actual = block_device(&opcodes);
    let mut expected = block_device(&opcodes);
    actual.cpu.pc = 0x8000_0018;
    expected.cpu.pc = 0x8000_0018;
    device::cache::icache_fill(&mut expected, 0, 0x18);
    device::cpu::map_instructions(&mut expected);
    for (idx, opcode) in opcodes[6..8].iter().copied().enumerate() {
        expected.cpu.pc_phys = 0x18 + idx as u64 * 4;
        expected.cpu.gpr[0] = 0;
        device::cpu::decode_opcode(&expected, opcode)(&mut expected, opcode);
        match expected.cpu.branch_state.state {
            device::cpu::State::Step => expected.cpu.pc += 4,
            device::cpu::State::Take => {
                expected.cpu.pc += 4;
                expected.cpu.branch_state.state = device::cpu::State::DelaySlotTaken;
            }
            _ => unreachable!(),
        }
        device::cop0::add_cycles(&mut expected, 1);
    }

    assert!(run_cached_block(&mut actual, 0x18));
    assert_eq!(native_calls(), 2);
    assert_eq!(actual.cpu.pc, expected.cpu.pc);
    assert!(actual.cpu.branch_state.state == device::cpu::State::DelaySlotTaken);
    assert_eq!(actual.cpu.branch_state.pc, expected.cpu.branch_state.pc);
}

#[test]
fn superloop_chains_across_lines_and_tlb_pages_when_running() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    // 10 ALU instructions spanning two 32-byte icache lines, terminated by eret, mapped at 0x7F00_0000 (GoldenEye-style TLB).
    let mut opcodes = [0u32; 12];
    for (i, slot) in opcodes[..10].iter_mut().enumerate() {
        *slot = (9 << 26) | (1 << 21) | (1 << 16) | ((i as u32) + 1);
    }
    opcodes[10] = (16 << 26) | (16 << 21);

    let mut actual = block_device(&opcodes);
    actual.cpu.pc = 0x7F00_0000;
    actual.cpu.cop0.tlb_lut_r.insert(
        0x7F00_0000 >> 12,
        device::tlb::TlbLut {
            address: 0x8000_0FFF,
            cached: true,
        },
    );
    // Pre-warm line 1 so chained execution hits icache without side-effecting fill.
    device::cache::icache_fill(&mut actual, 0, 0);
    device::cache::icache_fill(&mut actual, 1, 0x20);
    actual.cpu.running = true;

    assert!(run_cached_block(&mut actual, 0));
    // Warm lines 0 and 1 fuse into ONE multi-line compiled block when running == true!
    assert_eq!(block_calls(), 1);
    assert_eq!(native_calls(), 10);
    assert_eq!(actual.cpu.gpr[1], 1 + 55);
    assert_eq!(actual.cpu.pc, 0x7F00_0028);
}

#[test]
fn inline_branch_event_and_idle_loop_match_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    // Test 1: event fires right after inline branch BEFORE its inline ALU delay slot.
    let opcodes = [
        (9 << 26) | (1 << 16) | 7,             // addiu r1, r0, 7
        (4 << 26) | (1 << 21) | (1 << 16) | 4, // beq r1, r1, +4 (taken)
        (9 << 26) | (2 << 16) | 9,             // delay: addiu r2, r0, 9 (must NOT execute yet!)
        (16 << 26) | (16 << 21),
    ];
    let mut actual = block_device(&opcodes);
    let mut expected = block_device(&opcodes);
    device::cache::icache_fill(&mut actual, 0, 0);
    device::cache::icache_fill(&mut expected, 0, 0);
    let deadline = actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] + 1;
    device::events::create_event_at(&mut actual, device::events::EVENT_TYPE_COMPARE, deadline);
    device::events::create_event_at(&mut expected, device::events::EVENT_TYPE_COMPARE, deadline);
    device::cpu::map_instructions(&mut expected);
    run_interpreter_prefix(&mut expected, &opcodes[..2]);
    device::events::trigger_event(&mut expected);

    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(native_calls(), 2);
    assert_eq!(
        actual.cpu.gpr[2], 0,
        "delay slot must not run before event after branch"
    );
    assert_eq!(actual.cpu.pc, expected.cpu.pc);
    assert!(actual.cpu.branch_state.state == expected.cpu.branch_state.state);

    // Test 2: relative idle loop (beq r0, r0, -1; nop) fast-forwards COUNT to next_event_count.
    clear_block_cache();
    reset_counters();
    let idle = [0x1000_FFFFu32, 0, (16 << 26) | (16 << 21)];
    let mut idle_dev = block_device(&idle);
    device::cache::icache_fill(&mut idle_dev, 0, 0);
    device::events::create_event_at(&mut idle_dev, device::events::EVENT_TYPE_COMPARE, 50_000);
    assert!(run_cached_block(&mut idle_dev, 0));
    assert_eq!(idle_dev.cpu.cop0.regs[device::cop0::COP0_COUNT_REG], 50_001);
}

#[test]
fn memory_delay_matches_interpreter_on_hits_misses_and_events() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    for branch in [0x0c00_0008, 0x5000_0007, 0x0423_0007, 0x17e0_0007, 0x13e0_0007] {
        for slot in [0xac5f_0000, 0x8c5f_0000] { // sw/lw ra, 0(r2)
            for (warm, event) in [(false, false), (true, false), (true, true)] {
                clear_block_cache();
                let program = [branch, slot];
                let mut actual = block_device(&program);
                let mut expected = block_device(&program);
                device::cpu::map_instructions(&mut expected);
                for dev in [&mut actual, &mut expected] {
                    dev.cpu.gpr[2] = 0xffff_ffff_8000_0200;
                    dev.cpu.gpr[31] = 0x1234;
                    dev.rdram.mem[512..516].copy_from_slice(&0x8123_4567u32.to_ne_bytes());
                    device::cache::icache_fill(dev, 0, 0);
                    if warm { device::cache::dcache_read(dev, 512, 512); }
                    if event {
                        let now = dev.cpu.cop0.regs[device::cop0::COP0_COUNT_REG];
                        device::events::create_event_at(dev, device::events::EVENT_TYPE_COMPARE, now);
                    }
                }
                reset_counters();
                assert!(run_cached_block(&mut actual, 0));
                if event {
                    run_interpreter_prefix(&mut expected, &program[..1]);
                    device::events::trigger_event(&mut expected);
                    assert_eq!(native_calls(), 1);
                } else {
                    run_interpreter_prefix(&mut expected, &program);
                    if !warm {
                        let state = if branch == 0x13e0_0007 {
                            device::cpu::State::DelaySlotNotTaken
                        } else {
                            device::cpu::State::DelaySlotTaken
                        };
                        assert!(actual.cpu.branch_state.state == state);
                        assert_eq!(actual.cpu.pc, 0x8000_0004);
                        assert_eq!(native_calls(), 1);
                        run_interpreter_prefix(&mut actual, &program[1..]);
                    } else {
                        assert_eq!(native_calls(), 2);
                    }
                }
                assert_eq!(actual.cpu.pc, expected.cpu.pc);
                assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
                assert!(actual.cpu.branch_state.state == expected.cpu.branch_state.state);
                assert_eq!(actual.cpu.cop0.regs, expected.cpu.cop0.regs);
                assert_eq!(postcard::to_stdvec(&actual.memory).unwrap(), postcard::to_stdvec(&expected.memory).unwrap());
            }
        }
    }
}

#[test]
fn register_jump_and_zero_likely_memory_slots_match_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    // (branch, r1, r3, delay slot runs, target is aligned)
    let branches = [
        (0x0020_0008, 0xffff_ffff_8000_0100u64, 0u64, true, true), // jr r1
        (0x0020_f809, 0xffff_ffff_8000_0100, 0, true, true),       // jalr ra, r1
        (0x0020_0008, 0xffff_ffff_8000_0102, 0, true, false),      // jr, misaligned target
        (0x0020_f809, 0xffff_ffff_8000_0101, 0, true, false),      // jalr, misaligned target
        (0x5860_0007, 0, 0, true, true),                           // blezl r3 taken, zero
        (0x5860_0007, 0, u64::MAX, true, true),                    // blezl r3 taken, negative
        (0x5860_0007, 0, 1 << 32, false, true),                    // blezl r3 annulled
        (0x5c60_0007, 0, 1 << 32, true, true),                     // bgtzl r3 taken
        (0x5c60_0007, 0, 0, false, true),                          // bgtzl r3 annulled, zero
        (0x5c60_0007, 0, u64::MAX, false, true),                   // bgtzl r3 annulled, negative
    ];
    // lb lh lw lbu lhu lwu sb sh sw ld sd; `None` is an ALU slot.
    let slots = [32u32, 33, 35, 36, 37, 39, 40, 41, 43, 55, 63].map(Some);
    for (branch, r1, r3, runs_slot, aligned) in branches {
        for slot in slots.into_iter().chain([None]) {
            // Unaligned data addresses fault in the slot for everything but bytes.
            for (warm, offset) in [(false, 0u32), (true, 0), (true, 8), (true, 1)] {
                clear_block_cache();
                // The slot overwrites r1, the register `jr` and `jalr` read.
                let slot_word = slot.map_or(0x2401_0009, |op| {
                    (op << 26) | (2 << 21) | (1 << 16) | offset
                });
                let program = [branch, slot_word];
                let mut actual = block_device(&program);
                let mut expected = block_device(&program);
                device::cpu::map_instructions(&mut expected);
                for dev in [&mut actual, &mut expected] {
                    dev.cpu.gpr[1] = r1;
                    dev.cpu.gpr[2] = 0xffff_ffff_8000_0200;
                    dev.cpu.gpr[3] = r3;
                    for (i, byte) in dev.rdram.mem[512..528].iter_mut().enumerate() {
                        *byte = 0x81 + i as u8 * 7;
                    }
                    device::cache::icache_fill(dev, 0, 0);
                    if warm {
                        device::cache::dcache_read(dev, 512, 512);
                    }
                }
                reset_counters();
                assert!(run_cached_block(&mut actual, 0));
                let label = format!("{branch:08x} {slot_word:08x} warm={warm}");
                let is_byte = matches!(slot, Some(32 | 36 | 40));
                let native_slot = slot.is_none() || (warm && (offset != 1 || is_byte));
                let steps = if runs_slot { 2 } else { 1 };
                run_interpreter_prefix(&mut expected, &program[..steps]);
                if runs_slot && !(native_slot && aligned) {
                    // Only the branch retired. The interpreter runs the slot and any fault.
                    assert_eq!(native_calls(), 1, "{label}");
                    run_interpreter_prefix(&mut actual, &program[1..]);
                } else {
                    assert_eq!(native_calls(), steps as u64, "{label}");
                }
                assert_eq!(actual.cpu.pc, expected.cpu.pc, "{label}");
                assert_eq!(actual.cpu.gpr, expected.cpu.gpr, "{label}");
                assert!(actual.cpu.branch_state.state == expected.cpu.branch_state.state, "{label}");
                assert_eq!(actual.cpu.cop0.regs, expected.cpu.cop0.regs, "{label}");
                assert_eq!(
                    postcard::to_stdvec(&actual.memory).unwrap(),
                    postcard::to_stdvec(&expected.memory).unwrap(),
                    "{label}"
                );
            }
        }
    }
}

#[test]
fn chained_refills_and_loop_exits_match_interpreter_at_every_event_time() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    clear_block_cache();
    const START: u64 = 0xffff_ffff_8000_0000;
    let mut prog = vec![0u32; 0x4020 / 4];
    prog[0] = 0x2463_ffff; // addiu r3, r3, -1
    prog[1] = 0x1460_fffe; // bne r3, r0, 0 (self loop with a linked exit)
    prog[2] = 0x2484_0001; // addiu r4, r4, 1
    prog[3] = (3 << 26) | (0x4000 >> 2); // jal 0x4000, which evicts line 0
    prog[4] = 0xac5f_0200; // sw ra, 0x200(r2)
    prog[5] = 0x24a5_ffff; // addiu r5, r5, -1
    prog[6] = 0x5ca0_fff9; // bgtzl r5, 0
    prog[7] = 0xdc46_0200; // ld r6, 0x200(r2)
    prog[8] = 0x24e7_0001; // addiu r7, r7, 1
    prog[9] = 0x24e7_0001;
    prog[10] = 13; // break
    prog[0x1000] = 0x2403_0003; // addiu r3, r0, 3
    prog[0x1001] = 0x03e0_0008; // jr ra
    prog[0x1002] = 0x9048_0203; // lbu r8, 0x203(r2)
    let mut actual = block_device(&prog);
    let mut expected = block_device(&prog);
    device::cpu::map_instructions(&mut expected);
    for dev in [&mut actual, &mut expected] {
        dev.cpu.running = true;
        dev.cpu.gpr[2] = START;
    }

    let mut interrupted = 0;
    for round in 0..400u64 {
        // The last round has no event and must stay in the superloop until `break`.
        let quiet = round == 399;
        for dev in [&mut actual, &mut expected] {
            dev.cpu.pc = START;
            dev.cpu.branch_state.state = device::cpu::State::Step;
            dev.cpu.gpr[3] = 3;
            dev.cpu.gpr[5] = 4;
            dev.cpu.cop0.regs[device::cop0::COP0_CAUSE_REG] = 0;
            dev.cpu.cop0.regs[device::cop0::COP0_STATUS_REG] = 0x8001;
            let now = dev.cpu.cop0.regs[device::cop0::COP0_COUNT_REG];
            let deadline = now + if quiet { 1 << 30 } else { round };
            device::events::create_event_at(dev, device::events::EVENT_TYPE_COMPARE, deadline);
        }
        let (mut entries, mut steps) = (0, 0);
        while actual.cpu.pc != START + 40 && actual.cpu.pc != START + 0x180 {
            let phys = actual.cpu.pc & 0x1fff_ffff;
            actual.cpu.pc_phys = phys;
            let before = native_calls();
            let ran = actual.cpu.branch_state.state == device::cpu::State::Step
                && run_cached_block(&mut actual, phys);
            let delta = if ran {
                native_calls() - before
            } else {
                super::oracle::step_interpreter_once(&mut actual);
                1
            };
            for _ in 0..delta {
                super::oracle::step_interpreter_once(&mut expected);
            }
            if let Some((line, fill_phys)) = CHAIN_FILL.take().filter(|_| ran) {
                device::cache::icache_fill(&mut expected, line, fill_phys);
            }
            entries += 1;
            steps += delta;
            assert!(steps < 1000, "round {round}");
            assert_eq!(actual.cpu.pc, expected.cpu.pc, "round {round}");
            assert_eq!(actual.cpu.gpr, expected.cpu.gpr, "round {round}");
            assert!(actual.cpu.branch_state.state == expected.cpu.branch_state.state);
            assert_eq!(actual.cpu.cop0.regs, expected.cpu.cop0.regs, "round {round}");
        }
        interrupted += u32::from(actual.cpu.pc == START + 0x180);
        if quiet {
            assert_eq!(entries, 1, "refills left the superloop");
        }
    }
    assert!(interrupted > 100, "events must land inside the program: {interrupted}");
}

#[test]
fn inline_dcache_hit_and_miss_match_interpreter_cycles_and_dirty_state() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    clear_block_cache();
    let opcodes = [
        (15 << 26) | (1 << 16) | 0x8000,             // lui r1, 0x8000
        (13 << 26) | (1 << 21) | (1 << 16) | 0x0200, // ori r1, r1, 0x0200
        (43 << 26) | (1 << 21) | (2 << 16),          // sw r2, 0(r1)  -> cold dcache miss + fill
        (35 << 26) | (1 << 21) | (3 << 16),          // lw r3, 0(r1)  -> warm inline dcache HIT!
        (43 << 26) | (1 << 21) | (4 << 16) | 4,      // sw r4, 4(r1)  -> warm inline dcache HIT!
        (35 << 26) | (1 << 21) | (5 << 16) | 4,      // lw r5, 4(r1)  -> warm inline dcache HIT!
        (16 << 26) | (16 << 21),
    ];
    let initial = block_device(&opcodes);
    let mut actual = device::Device::new(false);
    let mut expected = device::Device::new(false);
    actual.clone_state(&initial);
    expected.clone_state(&initial);
    for dev in [&mut actual, &mut expected] {
        dev.cpu.gpr[2] = 0xDEAD_BEEF;
        dev.cpu.gpr[4] = 0xCAFE_BABE;
    }
    device::cache::icache_fill(&mut expected, 0, 0);
    device::cpu::map_instructions(&mut expected);
    run_interpreter_prefix(&mut expected, &opcodes[..6]);

    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    assert_eq!(
        actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
        expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG]
    );
    assert_eq!(
        postcard::to_stdvec(&actual.memory).unwrap(),
        postcard::to_stdvec(&expected.memory).unwrap()
    );
}

#[test]
fn inline_dcache_dword_hit_matches_interpreter_cycles_and_dirty_state() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    clear_block_cache();
    let opcodes = [
        (15 << 26) | (1 << 16) | 0x8000,             // lui r1, 0x8000
        (13 << 26) | (1 << 21) | (1 << 16) | 0x0200, // ori r1, r1, 0x0200
        (35 << 26) | (1 << 21) | (6 << 16),          // lw r6, 0(r1)  -> cold dcache miss + fill
        (63 << 26) | (1 << 21) | (2 << 16) | 8,      // sd r2, 8(r1)  -> inline dword HIT
        (55 << 26) | (1 << 21) | (3 << 16) | 8,      // ld r3, 8(r1)  -> inline dword HIT
        (55 << 26) | (1 << 21) | (5 << 16),          // ld r5, 0(r1)  -> inline dword HIT
        (63 << 26) | (1 << 21),                      // sd r0, 0(r1)  -> inline dword HIT
        (16 << 26) | (16 << 21),
    ];
    let initial = block_device(&opcodes);
    let mut actual = device::Device::new(false);
    let mut expected = device::Device::new(false);
    actual.clone_state(&initial);
    expected.clone_state(&initial);
    for dev in [&mut actual, &mut expected] {
        dev.cpu.gpr[2] = 0x0123_4567_89AB_CDEF;
    }
    device::cache::icache_fill(&mut expected, 0, 0);
    device::cpu::map_instructions(&mut expected);
    run_interpreter_prefix(&mut expected, &opcodes[..7]);

    assert!(run_cached_block(&mut actual, 0));
    assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    assert_eq!(actual.cpu.gpr[3], 0x0123_4567_89AB_CDEF);
    assert_eq!(
        actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
        expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG]
    );
    assert_eq!(
        postcard::to_stdvec(&actual.memory).unwrap(),
        postcard::to_stdvec(&expected.memory).unwrap()
    );
}

#[test]
fn block_store_aborts_cleanly_when_mmio_replaces_pc() {
    // Simulates savestate/reset replacing cpu.pc during an MMIO store in the middle of a block.
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    clear_block_cache();
    let opcodes = [
        (15 << 26) | (1 << 16) | 0xA440,        // lui r1, 0xA440
        (43 << 26) | (1 << 21) | (2 << 16) | 4, // sw r2, 4(r1)
        (9 << 26) | (3 << 16) | 0x777,          // must NOT run after state replacement!
        (16 << 26) | (16 << 21),
    ];
    let mut state = block_device(&opcodes);
    state.memory.memory_map_write[0x0440_0000 >> 16] = |dev, _, _, _| {
        dev.cpu.pc = 0x8012_3450;
        dev.cpu.gpr[9] = 0xCAFE;
    };

    assert!(run_cached_block(&mut state, 0));
    assert_eq!(native_calls(), 2);
    assert_eq!(
        state.cpu.gpr[3], 0,
        "post-load instructions in old block must not execute"
    );
    assert_eq!(state.cpu.gpr[9], 0xCAFE);
    assert_eq!(state.cpu.pc, 0x8012_3454);
}

#[test]
fn mapped_special_dispatch_reaches_native_handlers() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    let mut state = device::Device::new(false);
    device::cpu::map_instructions(&mut state);
    device::cop0::map_instructions(&mut state);
    install(&mut state);
    state.cpu.gpr[1] = 0x8000_0000;
    state.cpu.gpr[2] = 3;
    for function in [0, 33, 35, 36, 37, 38, 39] {
        let opcode = (1 << 21) | (2 << 16) | (3 << 11) | function;
        device::cpu::decode_opcode(&state, opcode)(&mut state, opcode);
    }
    assert_eq!(native_calls(), 7);
    assert_eq!(fallback_calls(), 0);
}

type InstructionFn = fn(&mut device::Device, u32);

#[test]
fn native_special_alu_family_matches_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    let cases: &[(InstructionFn, InstructionFn, u32)] = &[
        (addu, device::cpu_instructions::addu, 33),
        (subu, device::cpu_instructions::subu, 35),
        (and_, device::cpu_instructions::and, 36),
        (bit_or, device::cpu_instructions::or, 37),
        (xor, device::cpu_instructions::xor, 38),
        (nor, device::cpu_instructions::nor, 39),
    ];
    for (native, interpreter, function) in cases {
        for (source, target) in [(u64::MAX, 2), (0x7FFF_FFFF, 1), (0x8000_0000, 0xFFFF_FFFF)] {
            let opcode = (1 << 21) | (2 << 16) | (3 << 11) | *function;
            let mut expected = device::Device::new(false);
            let mut actual = device::Device::new(false);
            expected.cpu.gpr[1] = source;
            expected.cpu.gpr[2] = target;
            actual.cpu.gpr[1] = source;
            actual.cpu.gpr[2] = target;
            interpreter(&mut expected, opcode);
            native(&mut actual, opcode);
            assert_eq!(actual.cpu.gpr, expected.cpu.gpr, "function {function}");
        }
    }
    assert_eq!(native_calls(), 18);
    assert_eq!(fallback_calls(), 0);
}

#[test]
fn failed_native_setup_falls_back_to_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    reset_counters();
    let mut state = device::Device::new(false);
    state.cpu.gpr[1] = 9;

    execute_single(
        &mut state,
        ORI_R2_R1_00A5,
        Err("injected"),
        device::cpu_instructions::ori,
    );

    assert_eq!(state.cpu.gpr[2], 9 | 0xA5);
    assert_eq!(native_calls(), 0);
    assert_eq!(fallback_calls(), 1);
}

#[test]
fn native_addiu_matches_interpreter_for_sign_wrap_and_zero_destination() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    reset_counters();
    for source in [0xFFFF_FFFFu64, 0x7FFF_FFFF, 0xFFFF_FFFF_8000_0000] {
        for opcode in [
            (9 << 26) | (1 << 21) | (2 << 16) | 1,
            (9 << 26) | (1 << 21) | (2 << 16) | 0xFFFF,
            (9 << 26) | (1 << 21) | 0x8000,
        ] {
            let mut expected = device::Device::new(false);
            let mut actual = device::Device::new(false);
            expected.cpu.gpr[1] = source;
            actual.cpu.gpr[1] = source;

            device::cpu_instructions::addiu(&mut expected, opcode);
            addiu(&mut actual, opcode);

            assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
        }
    }
    assert_eq!(native_calls(), 9);
    assert_eq!(fallback_calls(), 0);
}

#[test]
fn failed_setup_uses_matching_interpreter_handler() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    reset_counters();
    let cases: &[(InstructionFn, u32)] = &[
        (device::cpu_instructions::ori, ORI_R2_R1_00A5),
        (
            device::cpu_instructions::addiu,
            (9 << 26) | (1 << 21) | (2 << 16) | 1,
        ),
        (
            device::cpu_instructions::sll,
            (1 << 16) | (2 << 11) | (1 << 6),
        ),
        (
            device::cpu_instructions::addu,
            (1 << 21) | (2 << 16) | (3 << 11) | 33,
        ),
    ];
    for (fallback, opcode) in cases {
        let mut state = device::Device::new(false);
        state.cpu.gpr[1] = 0xFFFF_FFFF;
        state.cpu.gpr[2] = 2;
        let mut expected = device::Device::new(false);
        expected.cpu.gpr[1] = state.cpu.gpr[1];
        expected.cpu.gpr[2] = state.cpu.gpr[2];
        fallback(&mut expected, *opcode);
        execute_single(&mut state, *opcode, Err("injected"), *fallback);
        assert_eq!(state.cpu.gpr, expected.cpu.gpr);
    }
    assert_eq!(native_calls(), 0);
    assert_eq!(fallback_calls(), 4);
}

#[test]
fn disabled_ori_uses_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(false);
    reset_counters();
    let mut state = device::Device::new(false);
    state.cpu.gpr[1] = 7;
    ori(&mut state, ORI_R2_R1_00A5);
    assert_eq!(state.cpu.gpr[2], 7 | 0xA5);
    assert_eq!(native_calls(), 0);
    assert_eq!(fallback_calls(), 0);
    set_enabled(true);
}

#[test]
fn dual_view_rw_rx_section_packs_blocks_without_page_flips() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    clear_block_cache();
    let op_a = [
        (9 << 26) | (1 << 16) | 11,
        (9 << 26) | (2 << 16) | 22,
        (16 << 26) | (16 << 21),
        0,
        0,
        0,
        0,
        0,
    ];
    let op_b = [
        (9 << 26) | (1 << 16) | 33,
        (9 << 26) | (2 << 16) | 44,
        (16 << 26) | (16 << 21),
        0,
        0,
        0,
        0,
        0,
    ];
    let f1 = cached_block_for_test(0x8000_0000, 0, 0, op_a).expect("block A compiled");
    let f2 = cached_block_for_test(0x8000_0020, 0x20, 0, op_b).expect("block B compiled");
    let delta = (f2 as usize).abs_diff(f1 as usize);
    assert!(
        delta > 0 && delta < 1024,
        "dual-view RW/RX section must pack adjacent blocks densely inside the same page (delta={delta})"
    );
}

fn load_rsp_ucode(dev: &mut device::Device, words: &[u32]) {
    for (i, &op) in words.iter().enumerate() {
        let off = 0x1000 + i * 4;
        dev.rsp.mem[off..off + 4].copy_from_slice(&op.to_be_bytes());
        dev.rsp.cpu.instructions[i] = device::rsp_cpu::decode_opcode(dev, op);
    }
    super::rsp_jit::notify_imem_write();
}

fn queue_sp_dma(dev: &mut device::Device, mem: u32, dram: u32, length_reg: u32, to_dram: bool) {
    let trigger = if to_dram { 12 } else { 8 };
    for (reg, value) in [(0, mem), (4, dram), (trigger, length_reg)] {
        device::rsp_interface::write_regs(dev, reg, value, u32::MAX);
    }
}

#[test]
fn event_insert_matches_full_scan_with_ties_and_replacements() {
    use device::events::*;
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    let mut expected = block_device(&[]);
    let mut actual = block_device(&[]);
    device::cpu::map_instructions(&mut expected);
    let mut seed = 42u32;
    for step in 0..10_000 {
        seed = seed.wrapping_mul(1664525).wrapping_add(1013904223);
        let name = 1 + (seed as usize % (EVENT_TYPE_COUNT - 1));
        let delay = u64::from((seed >> 16) & 7);
        for dev in [&mut expected, &mut actual] {
            match step % 11 {
                0 | 1 => remove_event(dev, name),
                2 => create_event_at(dev, name, u64::MAX),
                3 => translate_events(dev, 1, 0),
                _ => create_event(dev, name, delay),
            }
        }
        assert_eq!(actual.cpu.next_event_count, expected.cpu.next_event_count);
        assert_eq!(actual.cpu.next_event, expected.cpu.next_event);
    }
}

#[test]
fn queued_dma_matches_word_copy_and_event_order() {
    use device::events::*;
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    let mut expected = block_device(&[]);
    let mut actual = block_device(&[]);
    device::cpu::map_instructions(&mut expected);
    for dev in [&mut expected, &mut actual] {
        for (i, b) in dev.rsp.mem.iter_mut().enumerate() {
            *b = (i ^ (i >> 8)) as u8;
        }
    }
    let end = actual.rdram.mem.len() as u32;
    for (mem, dram, length, to_dram) in [
        (0, 0, 7, true), (8, 64, 95 | (8 << 20), true), (0xff8, 256, 15, true),
        (0x1000, 512, 63, true), (32, 640, 0x100f | (16 << 20), true),
        (0, end - 8, 95, true), (0, 1024, 4095, true), (32, 1024, 319, false),
        (0xff8, 1024, 71, false), (8, end - 8, 31, false), (128, 1024, 71, false),
    ] {
        for dev in [&mut expected, &mut actual] {
            queue_sp_dma(dev, mem, dram, length, to_dram);
            queue_sp_dma(dev, 16, 8192, 95, true);
            assert_eq!(dev.cpu.next_event, EVENT_TYPE_SPDMA);
            dev.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] = dev.cpu.next_event_count;
            // The queued 96-byte row takes 37 + floor(96 * 217 / 1000) cycles.
            create_event(dev, EVENT_TYPE_DP, 57);
            trigger_event(dev);
            assert_eq!(dev.cpu.next_event, EVENT_TYPE_DP);
            remove_event(dev, EVENT_TYPE_DP);
            assert_eq!(dev.cpu.next_event, EVENT_TYPE_SPDMA);
        }
        assert_eq!(actual.cpu.next_event_count, expected.cpu.next_event_count);
        assert!(actual.cpu.events == expected.cpu.events);
        assert_eq!(actual.rsp.regs, expected.rsp.regs);
        assert!(actual.rsp.mem == expected.rsp.mem);
        assert!(actual.rdram.mem[..] == expected.rdram.mem[..]);
        for dev in [&mut expected, &mut actual] {
            trigger_event(dev);
            assert_eq!(dev.cpu.next_event, EVENT_TYPE_COMPARE);
            assert_eq!(dev.cpu.next_event_count, dev.cpu.events[EVENT_TYPE_COMPARE].count);
        }
    }
}

#[test]
#[ignore = "Release A/B of queued SP DMA and scheduler dispatch"]
fn sp_dma_bench() {
    use super::scheduling::{STOCK_DMA, STOCK_EVENTS};
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    let mut dev = block_device(&[]);
    for (length, to_dram) in [(8, true), (96, true), (72, false), (320, false)] {
        for mode in [0, 1, 2, 3, 3, 2, 1, 0, 0, 1, 2, 3, 3, 2, 1, 0] {
            STOCK_EVENTS.set(mode & 1 == 0);
            STOCK_DMA.set(mode & 2 == 0);
            let start = std::time::Instant::now();
            for i in 0..500_000 {
                queue_sp_dma(&mut dev, 0, (i & 1023) * 8, length - 1, to_dram);
                queue_sp_dma(&mut dev, 64, 16384, length - 1, to_dram);
                device::events::trigger_event(&mut dev);
                device::events::trigger_event(&mut dev);
                std::hint::black_box(&dev);
            }
            println!("DMA {length} {mode} {}", start.elapsed().as_micros());
        }
    }
}

#[test]
fn rsp_single_step_executes_exactly_one_instruction() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    let mut dev = block_device(&[]);
    device::rsp_cpu::init(&mut dev);
    load_rsp_ucode(&mut dev, &[0x2401_0007, 0x2401_0009, 13]);
    dev.rsp.cpu.sync_point = true;
    device::rsp_cpu::run(&mut dev);
    assert_eq!(dev.rsp.cpu.gpr[1], 7);
    assert_eq!(dev.rsp.regs2[device::rsp_interface::SP_PC_REG], 4);
}

#[test]
#[ignore = "Release timing of short RSP bursts at polling boundaries"]
fn rsp_poll_bench() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    let mut dev = block_device(&[]);
    device::rsp_cpu::init(&mut dev);
    super::rsp_jit::clear_rsp_cache();
    dev.rsp.cpu.gpr[1] = 1;
    load_rsp_ucode(&mut dev, &[0, 0x1420_fffe, 0, 13]);
    device::rsp_cpu::run(&mut dev);
    let start = std::time::Instant::now();
    let mut cycles = 0;
    for _ in 0..1_000_000 {
        dev.rsp.cpu.sync_point = false;
        cycles += device::rsp_cpu::run(&mut dev);
    }
    println!("poll cycles={cycles} elapsed={:?}", start.elapsed());
    assert_eq!(cycles, 4_000_000);
    assert!(dev.rsp.cpu.sync_point && !dev.rsp.cpu.broken);
    assert_eq!(super::rsp_jit::rsp_jit_runs(), 1_000_001);
}

#[test]
fn rsp_semaphore_wait_matches_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    // lui r5; L: bltz r5, exit; mfc0 r3, SP_SEMAPHORE; bnez r3, L; addi r5, r5, -1; break
    let program = [0x3c05_0000, 0x04a0_0003, 0x4003_3800, 0x1460_fffd, 0x20a5_ffff, 13, 13];
    for (lui, release_at) in [(0u32, usize::MAX), (0, 0), (0x20, 1), (0x20, 7)] {
        super::rsp_jit::clear_rsp_cache();
        let mut expected = device::Device::new(false);
        let mut actual = device::Device::new(false);
        for dev in [&mut expected, &mut actual] {
            device::cpu::map_instructions(dev);
            device::rsp_cpu::init(dev);
            dev.rsp.regs[device::rsp_interface::SP_SEMAPHORE_REG] = 1;
            let mut words = program;
            // A short timeout expires; the long one is released first.
            words[0] = if lui == 0 { 0x2005_0004 } else { words[0] | lui };
            load_rsp_ucode(dev, &words);
        }
        install(&mut actual);
        for pass in 0..12 {
            for dev in [&mut expected, &mut actual] {
                dev.rsp.cpu.sync_point = false;
                if pass == release_at {
                    dev.rsp.regs[device::rsp_interface::SP_SEMAPHORE_REG] = 0;
                }
            }
            let label = format!("lui={lui:x} release={release_at} pass={pass}");
            assert_eq!(
                device::rsp_cpu::run(&mut expected),
                device::rsp_cpu::run(&mut actual),
                "{label}"
            );
            assert_eq!(
                postcard::to_stdvec(&expected.rsp).unwrap(),
                postcard::to_stdvec(&actual.rsp).unwrap(),
                "{label}"
            );
            if expected.rsp.cpu.broken {
                break;
            }
        }
        assert!(actual.rsp.cpu.broken);
    }
}

#[test]
fn semaphore_wait_keeps_cpu_code_native_and_exact() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    let program = [
        0x2463_ffff, // addiu r3, r3, -1
        0xac44_0200, // sw r4, 0x200(r2)
        0x8c45_0200, // lw r5, 0x200(r2)
        0x2484_0001, // addiu r4, r4, 1
        0x1460_fffb, // bne r3, r0, 0
        0x0085_3021, // addu r6, r4, r5
        0x24e7_0001, // addiu r7, r7, 1
        13,          // break
    ];
    let mut entries = [0; 2];
    for (case, timeout) in [2u32, 10_000].into_iter().enumerate() {
        clear_block_cache();
        super::rsp_jit::clear_rsp_cache();
        let mut actual = block_device(&program);
        let mut expected = block_device(&program);
        device::cpu::map_instructions(&mut expected);
        for dev in [&mut actual, &mut expected] {
            device::rsp_cpu::init(dev);
            load_rsp_ucode(
                dev,
                &[0x2005_0000 | timeout, 0x04a0_0003, 0x4003_3800, 0x1460_fffd, 0x20a5_ffff, 13],
            );
            dev.rsp.regs[device::rsp_interface::SP_SEMAPHORE_REG] = 1;
            dev.rsp.regs[device::rsp_interface::SP_STATUS_REG] = 0;
            dev.cpu.running = true;
            dev.cpu.pc = 0xffff_ffff_8000_0000;
            dev.cpu.gpr[2] = 0xffff_ffff_8000_0000;
            dev.cpu.gpr[3] = 500;
            device::events::create_event(dev, device::events::EVENT_TYPE_SP, 20);
            device::events::create_event(dev, device::events::EVENT_TYPE_COMPARE, 1 << 30);
        }
        while actual.cpu.pc as u32 != 0x8000_001c {
            let phys = actual.cpu.pc & 0x1fff_ffff;
            actual.cpu.pc_phys = phys;
            let before = native_calls();
            let ran = actual.cpu.branch_state.state == device::cpu::State::Step
                && run_cached_block(&mut actual, phys);
            let delta = if ran {
                native_calls() - before
            } else {
                super::oracle::step_interpreter_once(&mut actual);
                1
            };
            for _ in 0..delta {
                super::oracle::step_interpreter_once(&mut expected);
            }
            entries[case] += 1;
            assert_eq!(actual.cpu.pc, expected.cpu.pc);
            assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
            assert_eq!(actual.cpu.cop0.regs, expected.cpu.cop0.regs);
            assert!(actual.cpu.events == expected.cpu.events);
            assert_eq!(actual.cpu.next_event_count, expected.cpu.next_event_count);
            assert_eq!(
                postcard::to_stdvec(&actual.rsp).unwrap(),
                postcard::to_stdvec(&expected.rsp).unwrap()
            );
        }
        assert_eq!(actual.rsp.cpu.broken, timeout == 2);
    }
    assert!(entries[1] < 20, "the wait left native code: {entries:?}");
}

#[test]
fn rsp_register_waits_match_interpreter_and_skip_native_code() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    let (sp, dpc) = (0usize, 8usize);
    // (program, polled register, waiting value, released value, frozen while waiting, computed)
    let cases: [(&[u32], usize, u32, u32, bool, bool); 6] = [
        // L: mfc0 r3, DPC_STATUS; andi r3, r3, 0x40; bnez r3, L; nop; break
        (&[0x4003_5800, 0x3063_0040, 0x1460_fffd, 0, 13], dpc + 3, 0x60, 0, false, true),
        // The same on SP_STATUS SIG0, reading DPC_CURRENT in the slot.
        (&[0x4003_2000, 0x3063_0080, 0x1460_fffd, 0x4004_5000, 13], sp + 4, 0x80, 0, false, true),
        // L: mfc0 r3, DPC_CURRENT; beq r3, r4, L; nop; break, with the RDP frozen
        (&[0, 0x4003_5000, 0x1064_fffe, 0, 13], dpc + 2, 0, 8, true, true),
        // Two-instruction loop that suspends before its slot.
        (&[0x4003_5800, 0x1c60_fffe, 0, 13], dpc + 3, 0x40, 0, false, true),
        // A counter or a store in the loop must keep running for real.
        (&[0x4003_5800, 0x3063_0040, 0x1460_fffd, 0x20a5_0001, 13], dpc + 3, 0x60, 0, false, false),
        (&[0x4003_5800, 0x3063_0040, 0x1460_fffd, 0xac05_0000, 13], dpc + 3, 0x60, 0, false, false),
    ];
    for (case, (program, reg, wait, release, frozen, computed)) in cases.into_iter().enumerate() {
        super::rsp_jit::clear_rsp_cache();
        let mut expected = device::Device::new(false);
        let mut actual = device::Device::new(false);
        let set = |dev: &mut device::Device, value: u32, frozen: bool| {
            if reg >= dpc {
                dev.rdp.regs_dpc[reg - dpc] = value;
            } else {
                dev.rsp.regs[reg] = value;
            }
            dev.rdp.wait_frozen = frozen;
        };
        for dev in [&mut expected, &mut actual] {
            device::cpu::map_instructions(dev);
            device::rsp_cpu::init(dev);
            load_rsp_ucode(dev, program);
            set(dev, wait, frozen);
        }
        install(&mut actual);
        let native = super::rsp_jit::rsp_native_enters();
        for pass in 0..60 {
            if pass == 40 {
                set(&mut expected, release, false);
                set(&mut actual, release, false);
            }
            for dev in [&mut expected, &mut actual] {
                dev.rsp.cpu.sync_point = false;
                dev.rsp.last_status_value = None;
                dev.rdp.last_status_value = 0;
            }
            assert_eq!(
                device::rsp_cpu::run(&mut expected),
                device::rsp_cpu::run(&mut actual),
                "case {case} pass {pass}"
            );
            assert_eq!(
                postcard::to_stdvec(&expected.rsp).unwrap(),
                postcard::to_stdvec(&actual.rsp).unwrap(),
                "case {case} pass {pass}"
            );
            assert_eq!(expected.rdp.last_status_value, actual.rdp.last_status_value);
            if expected.rsp.cpu.broken {
                break;
            }
        }
        assert!(actual.rsp.cpu.broken, "case {case}");
        let entered = super::rsp_jit::rsp_native_enters() - native;
        assert_eq!(entered < 8, computed, "case {case} entered native code {entered} times");
    }
}

#[test]
fn rsp_poll_and_cop0_delay_match_interpreter_across_sync() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    for (branch, slot, value) in [
        (0x1420_fffe, 0x2421_ffff, 1), // bne taken; resume at addiu, then fall through
        (0x1420_fffe, 0x2421_ffff, 0),
        (0x03e0_0008, 0x4081_2000, 1), // jr ra; mtc0 SP_STATUS
        (0x1c20_0002, 0x4002_2000, 1), // bgtz; repeated mfc0 SP_STATUS must not rewind
        (0x1c20_0002, 0x4002_2000, 0),
        (0x0421_0002, 0x4081_0800, 7), // bgez; mtc0 SP_DRAM_ADDR
    ] {
        super::rsp_jit::clear_rsp_cache();
        let mut expected = device::Device::new(false);
        let mut actual = device::Device::new(false);
        for dev in [&mut expected, &mut actual] {
            device::cpu::map_instructions(dev);
            device::rsp_cpu::init(dev);
            dev.rsp.cpu.gpr[1] = value;
            dev.rsp.cpu.gpr[31] = 16;
            dev.rsp.last_status_value = Some(0);
            load_rsp_ucode(dev, &[0, branch, slot, 13, 13]);
        }
        install(&mut actual);
        for _ in 0..2 {
            expected.rsp.cpu.sync_point = false;
            actual.rsp.cpu.sync_point = false;
            assert_eq!(device::rsp_cpu::run(&mut expected), device::rsp_cpu::run(&mut actual));
            assert_eq!(postcard::to_stdvec(&expected.rsp).unwrap(), postcard::to_stdvec(&actual.rsp).unwrap(), "branch {branch:x}");
            if expected.rsp.cpu.broken { break; }
        }
        assert!(actual.rsp.cpu.broken);
    }
}

#[test]
fn rsp_jit_su_vu_dmem_and_dual_issue_match_interpreter() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    clear_block_cache();
    super::rsp_jit::clear_rsp_cache();

    let mut expected = device::Device::new(false);
    let mut actual = device::Device::new(false);
    for dev in [&mut expected, &mut actual] {
        device::memory::init(dev);
        device::cpu::map_instructions(dev);
        device::rsp_cpu::init(dev);
        for b in 0..256usize {
            dev.rsp.mem[b] = (b.wrapping_mul(37) ^ 0x5A) as u8;
        }
        dev.rsp.mem[0xFFD] = 0xDE;
        dev.rsp.mem[0xFFE] = 0xAD;
        dev.rsp.mem[0xFFF] = 0xBE;
    }
    // Install JIT only on `actual` so `expected` runs pure RSP interpreter!
    install(&mut actual);

    let cop2_vu = |ve: u32, vt: u32, vs: u32, vd: u32, func: u32| -> u32 {
        (18 << 26) | ((0x10 | (ve & 0xF)) << 21) | (vt << 16) | (vs << 11) | (vd << 6) | func
    };
    let lwc2 = |rs: u32, vt: u32, sub: u32, elem: u32, off7: i8| -> u32 {
        (50 << 26)
            | (rs << 21)
            | (vt << 16)
            | (sub << 11)
            | (elem << 7)
            | ((off7 as u8 as u32) & 0x7F)
    };
    let swc2 = |rs: u32, vt: u32, sub: u32, elem: u32, off7: i8| -> u32 {
        (58 << 26)
            | (rs << 21)
            | (vt << 16)
            | (sub << 11)
            | (elem << 7)
            | ((off7 as u8 as u32) & 0x7F)
    };

    // RSP program exercising SU ALU, wrapping DMEM, LWC2/SWC2, inline VU ops, loop + jal/jr + break.
    let ucode = [
        (9 << 26) | (1 << 16),          // 0: addiu $1, $0, 0
        (9 << 26) | (2 << 16) | 0x0010, // 1: addiu $2, $0, 16
        (9 << 26) | (3 << 16) | 0x0003, // 2: addiu $3, $0, 3 (loop counter)
        lwc2(1, 1, 4, 0, 0),            // 3: lqv $v1[0], 0($1)
        lwc2(2, 2, 4, 0, 0),            // 4: lqv $v2[0], 0($2)
        lwc2(1, 3, 3, 0, 1),            // 5: ldv $v3[0], 8($1)
        lwc2(1, 3, 3, 8, 2),            // 6: ldv $v3[8], 16($1)
        lwc2(1, 4, 2, 4, 3),            // 7: llv $v4[4], 12($1)
        lwc2(1, 4, 1, 2, 4),            // 8: lsv $v4[2], 8($1)
        lwc2(1, 4, 0, 7, 5),            // 9: lbv $v4[7], 5($1)
        // Loop at index 10 (PC = 0x28):
        cop2_vu(0, 2, 1, 5, 0),                     // 10: vmulf $v5, $v1, $v2
        cop2_vu(2, 3, 5, 6, 8),                     // 11: vmacf $v6, $v5, $v3[0q]
        cop2_vu(8, 4, 6, 7, 13),                    // 12: vmadm $v7, $v6, $v4[0]
        cop2_vu(0, 2, 7, 8, 14),                    // 13: vmadn $v8, $v7, $v2
        cop2_vu(0, 1, 8, 9, 15),                    // 14: vmadh $v9, $v8, $v1
        cop2_vu(0, 2, 1, 10, 4),                    // 15: vmudl $v10, $v1, $v2
        cop2_vu(0, 2, 1, 11, 5),                    // 16: vmudm $v11, $v1, $v2
        cop2_vu(0, 2, 1, 12, 6),                    // 17: vmudn $v12, $v1, $v2
        cop2_vu(0, 2, 1, 13, 7),                    // 18: vmudh $v13, $v1, $v2
        cop2_vu(0, 2, 1, 14, 12),                   // 19: vmadl $v14, $v1, $v2
        cop2_vu(0, 9, 6, 15, 20),                   // 20: vaddc $v15, $v6, $v9
        cop2_vu(0, 15, 7, 16, 16),                  // 21: vadd  $v16, $v7, $v15
        cop2_vu(0, 16, 8, 17, 21),                  // 22: vsubc $v17, $v8, $v16
        cop2_vu(0, 17, 9, 18, 17),                  // 23: vsub  $v18, $v9, $v17
        cop2_vu(0, 18, 5, 19, 19),                  // 24: vabs  $v19, $v5, $v18
        cop2_vu(0, 19, 16, 20, 41),                 // 25: vnand $v20, $v16, $v19
        cop2_vu(0, 20, 17, 21, 43),                 // 26: vnor  $v21, $v17, $v20
        cop2_vu(0, 21, 18, 22, 45),                 // 27: vnxor $v22, $v18, $v21
        cop2_vu(9, 0, 0, 23, 29),                   // 28: vsar  $v23, accm
        (9 << 26) | (3 << 21) | (3 << 16) | 0xFFFF, // 29: addiu $3, $3, -1
        (5 << 26) | (3 << 21) | ((-20i16 as u16) as u32), // 30: bne $3, $0, 10 (offset = 10 - 31 = -21? pc=120, target=40 => (40 - 124)/4 = -21)
        (9 << 26) | (4 << 21) | (4 << 16) | 7,            // 31: (delay) addiu $4, $4, 7
        // Call subroutine at index 38 (0x98):
        (3 << 26) | 38,                  // 32: jal 0x98
        (35 << 26) | (5 << 16) | 0x0FFE, // 33: (delay) lw $5, 0xFFE($0) (wrapping DMEM load!)
        swc2(0, 22, 4, 0, 4),            // 34: sqv $v22[0], 64($0)
        swc2(0, 23, 3, 0, 10),           // 35: sdv $v23[0], 80($0)
        (43 << 26) | (5 << 16) | 0x0FFE, // 36: sw $5, 0xFFE($0) (wrapping DMEM store!)
        13,                              // 37: break
        // Subroutine at index 38:
        (13 << 26) | (5 << 21) | (6 << 16) | 0x1234, // 38: ori $6, $5, 0x1234
        (31 << 21) | 8,                              // 39: jr $31
        (39) | (6 << 21) | (4 << 16) | (7 << 11),    // 40: (delay) nor $7, $6, $4
    ];
    let mut fixed_ucode = ucode;
    // Fix bne offset at index 30: sp_pc = 30*4 = 120; target = 10*4 = 40; (40 - 124)/4 = -21.
    fixed_ucode[30] = (5 << 26) | (3 << 21) | ((-21i16 as u16) as u32);

    load_rsp_ucode(&mut expected, &fixed_ucode);
    load_rsp_ucode(&mut actual, &fixed_ucode);

    let cyc_expected = device::rsp_cpu::run(&mut expected);
    let cyc_actual = device::rsp_cpu::run(&mut actual);

    assert_eq!(
        cyc_actual, cyc_expected,
        "RSP cycle return must match interpreter"
    );
    assert!(super::rsp_jit::rsp_jit_runs() >= 1);
    assert!(super::rsp_jit::compiled_rsp_blocks() >= 2);
    assert_eq!(actual.rsp.cpu.gpr, expected.rsp.cpu.gpr);
    assert_eq!(actual.rsp.regs2, expected.rsp.regs2);
    assert_eq!(&actual.rsp.mem[..], &expected.rsp.mem[..]);
    assert_eq!(
        postcard::to_stdvec(&actual.rsp).unwrap(),
        postcard::to_stdvec(&expected.rsp).unwrap(),
        "entire serialized RSP state (VPR, ACC, VCO/VCC/VCE, dual-issue state) must match bit-for-bit"
    );

    // Swap in a 2nd microcode, run, then swap 1st microcode back: 4-way per-PC cache must hit with 0 recompiles!
    let ucode2: [u32; 2] = [
        (9 << 26) | (10 << 16) | 99, // addiu $10, $0, 99
        13,                          // break
    ];
    load_rsp_ucode(&mut actual, &ucode2);
    actual.rsp.regs2[device::rsp_interface::SP_PC_REG] = 0;
    let _ = device::rsp_cpu::run(&mut actual);
    let compiles_before_swap_back = super::rsp_jit::compiled_rsp_blocks();

    load_rsp_ucode(&mut actual, &fixed_ucode);
    actual.rsp.regs2[device::rsp_interface::SP_PC_REG] = 0;
    let _ = device::rsp_cpu::run(&mut actual);
    assert_eq!(
        super::rsp_jit::compiled_rsp_blocks(),
        compiles_before_swap_back,
        "swapping back a previously compiled RSP microcode must hit 4-way per-PC cache with 0 recompiles"
    );
}

#[test]
#[ignore = "Release microbenchmark of the same 32-byte RDRAM refills in alternating order"]
fn icache_refill_bench() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    let mut dev = block_device(&[ORI_R2_R1_00A5, 0, 13, 0x4000_0000, 1, 2, 3, 4]);
    for i in 32..65536 {
        dev.rdram.mem[i] = dev.rdram.mem[i % 32];
    }
    for fast in [false, true, true, false, false, true, true, false] {
        let fill = if fast { fill_jit_line } else { device::cache::icache_fill };
        let start = std::time::Instant::now();
        for i in 0..2_000_000 {
            fill(&mut dev, i & 511, ((i & 2047) * 32) as u64);
            std::hint::black_box(&dev.memory.icache[i & 511]);
        }
        println!("line={fast} elapsed={:?}", start.elapsed());
    }
}

#[test]
fn jit_line_matches_word_reads_and_respects_custom_maps() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    let mut dev = block_device(&[ORI_R2_R1_00A5, 0, 13, 0x4000_0000, 1, 2, 3, 4]);
    for phys in [0x1c, 0x0100_001c, 0x0080_001c, 0x0200_001c] {
        if phys == 0x0200_001c {
            dev.memory.memory_map_read[0x200] = |_, addr, _| addr as u32;
        }
        let index = device::cache::icache_line(0x3000 | phys);
        let before = dev.cpu.cop0.regs[device::cop0::COP0_COUNT_REG];
        device::cache::icache_fill(&mut dev, index, phys);
        let expected = dev.memory.icache[index];
        let after = dev.cpu.cop0.regs[device::cop0::COP0_COUNT_REG];
        dev.memory.icache[index].valid = false;
        dev.memory.icache[index].words.fill(u32::MAX);
        fill_jit_line(&mut dev, index, phys);
        let actual = dev.memory.icache[index];
        assert!(actual.valid);
        assert_eq!(actual.tag, expected.tag);
        assert_eq!(actual.words, expected.words);
        assert_eq!(actual.instruction.map(|f| f as usize), expected.instruction.map(|f| f as usize));
        assert_eq!(dev.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] - after, after - before);
    }
}

#[test]
fn mapped_jump_cache_follows_tlb_remaps() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    clear_block_cache();
    let addiu = |reg: u32, imm: u16| (9 << 26) | (reg << 21) | (reg << 16) | u32::from(imm);
    let jr_ra = (31 << 21) | 8;
    let mut prog = vec![0u32; 0x3000 / 4];
    prog[0] = (3 << 26) | (0x1040 >> 2); // jal 0x7000_1040 (a different jr_cache slot from the caller)
    prog[1] = addiu(2, 1);
    prog[2] = addiu(3, 0xFFFF);
    prog[3] = (5 << 26) | (3 << 21) | u32::from(-4i16 as u16); // bne r3, r0, 0x7000_0000
    prog[4] = addiu(4, 1);
    prog[5] = 13; // break
    prog[0x410] = jr_ra;
    prog[0x411] = addiu(5, 1);
    prog[0x810] = jr_ra;
    prog[0x811] = addiu(6, 1);
    let mut dev = block_device(&prog);
    dev.cpu.running = true;

    // The callee page moves from physical 0x1000 to 0x2000 while the old i-cache line stays valid.
    for (round, callee_pfn) in [1u64, 2, 1].into_iter().enumerate() {
        let regs = &mut dev.cpu.cop0.regs;
        regs[device::cop0::COP0_ENTRYHI_REG] = 0x7000_0000;
        regs[device::cop0::COP0_PAGEMASK_REG] = 0;
        regs[device::cop0::COP0_ENTRYLO0_REG] = 0x1F;
        regs[device::cop0::COP0_ENTRYLO1_REG] = (callee_pfn << 6) | 0x1F;
        device::tlb::write(&mut dev, 0);
        dev.cpu.pc = 0x7000_0000;
        dev.cpu.gpr[3] = 8;
        let before = (dev.cpu.gpr[5], dev.cpu.gpr[6]);
        for _ in 0..64 {
            if dev.cpu.pc == 0x7000_0014 {
                break;
            }
            let pc = dev.cpu.pc;
            let (phys, cached, err) =
                device::tlb::get_physical_address(&mut dev, pc, device::memory::AccessType::Read);
            assert!(cached && !err);
            dev.cpu.pc_phys = phys;
            assert!(run_cached_block(&mut dev, phys));
        }
        assert_eq!(dev.cpu.pc, 0x7000_0014, "round {round}");
        let calls = (dev.cpu.gpr[5] - before.0, dev.cpu.gpr[6] - before.1);
        assert_eq!(calls, if callee_pfn == 1 { (8, 0) } else { (0, 8) }, "round {round}");
    }
}
#[test]
fn direct_rw_block_link_and_jr_cache_survive_icache_eviction() {
    let _guard = TEST_LOCK.lock().unwrap_or_else(|p| p.into_inner());
    set_enabled(true);
    clear_block_cache();

    // KSEG0 program spanning two 32B I-Cache lines:
    // 0x8000_0000 (line 0):
    //   0: jal 0x8000_0020        (calls leaf function on line 1 via cross-line Direct RW Link!)
    //   1: addiu $t0, $t0, 1      (delay slot)
    //   2: addiu $t1, $t1, -1
    //   3: bne $t1, $zero, 0x8000_0000
    //   4: addiu $t2, $t2, 3
    //   5: break (unsupported -> exits superloop cleanly)
    // 0x8000_0020 (line 1):
    //   8: addu $t0, $t0, $t2
    //   9: jr $ra                 (returns to 0x8000_0008 via `jr_cache`!)
    //  10: addiu $t3, $t3, 5
    let mut prog = [0u32; 16];
    prog[0] = (3 << 26) | (0x0000_0020 >> 2); // jal 0x8000_0020
    prog[1] = (9 << 26) | (8 << 21) | (8 << 16) | 1;
    prog[2] = (9 << 26) | (9 << 21) | (9 << 16) | 0xFFFF;
    prog[3] = (5 << 26) | (9 << 21) | ((-4i16 as u16) as u32); // bne $t1, $0, 0x8000_0000
    prog[4] = (9 << 26) | (10 << 21) | (10 << 16) | 3;
    prog[5] = 13; // break
    prog[8] = (8 << 21) | (10 << 16) | (8 << 11) | 33; // addu $t0, $t0, $t2
    prog[9] = (31 << 21) | 8; // jr $ra
    prog[10] = (9 << 26) | (11 << 21) | (11 << 16) | 5;

    let mut actual = block_device(&prog);
    actual.cpu.running = true;
    actual.cpu.gpr[9] = 4; // 4 loop iterations
    let mut expected = block_device(&prog);
    expected.cpu.running = true;
    expected.cpu.gpr[9] = 4;

    // Warm run 1 + run 2 (exercises Direct RW Link patching + `jr_cache` + I-Cache line eviction bail!)
    for round in 0..2 {
        if round == 1 {
            // Evict line 1 (callee) while line 0 -> line 1 Direct RW Link is already patched!
            actual.memory.icache[1].valid = false;
            expected.memory.icache[1].valid = false;
            actual.cpu.pc = 0x8000_0000;
            expected.cpu.pc = 0x8000_0000;
            actual.cpu.gpr[9] = 3;
            expected.cpu.gpr[9] = 3;
        }
        while actual.rdram.mem[(actual.cpu.pc as usize & 0xFF)..(actual.cpu.pc as usize & 0xFF) + 4]
            != 13u32.to_ne_bytes()
        {
            let before = native_calls();
            let phys = actual.cpu.pc & 0x1FFF_FFFF;
            actual.cpu.pc_phys = phys;
            assert!(run_cached_block(&mut actual, phys));
            let delta = native_calls() - before;
            for _ in 0..delta {
                expected.cpu.gpr[0] = 0;
                let exp_phys = expected.cpu.pc & 0x1FFF_FFFF;
                expected.cpu.pc_phys = exp_phys;
                let exp_virt = expected.cpu.pc;
                device::cache::icache_fetch(&mut expected, exp_virt, exp_phys);
                match expected.cpu.branch_state.state {
                    device::cpu::State::Step => expected.cpu.pc += 4,
                    device::cpu::State::Take => {
                        expected.cpu.pc += 4;
                        expected.cpu.branch_state.state = device::cpu::State::DelaySlotTaken;
                    }
                    device::cpu::State::NotTaken => {
                        expected.cpu.pc += 4;
                        expected.cpu.branch_state.state = device::cpu::State::DelaySlotNotTaken;
                    }
                    device::cpu::State::DelaySlotTaken => {
                        expected.cpu.pc = expected.cpu.branch_state.pc;
                        expected.cpu.branch_state.state = device::cpu::State::Step;
                    }
                    device::cpu::State::DelaySlotNotTaken => {
                        expected.cpu.pc += 4;
                        expected.cpu.branch_state.state = device::cpu::State::Step;
                    }
                    _ => unreachable!(),
                }
                device::cop0::add_cycles(&mut expected, 1);
            }
        }
        assert_eq!(
            actual.cpu.pc, expected.cpu.pc,
            "PC mismatch on round {round}"
        );
        assert_eq!(
            actual.cpu.gpr, expected.cpu.gpr,
            "GPR mismatch on round {round}"
        );
        assert_eq!(
            actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
            expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG],
            "COP0 Count mismatch (including icache_fill cycles!) on round {round}"
        );
    }
}
