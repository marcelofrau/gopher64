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
