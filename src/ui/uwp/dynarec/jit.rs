use crate::device;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};

static ENABLED: AtomicBool = AtomicBool::new(cfg!(target_vendor = "uwp"));
static NATIVE_CALLS: AtomicU64 = AtomicU64::new(0);
static FALLBACK_CALLS: AtomicU64 = AtomicU64::new(0);

pub fn set_enabled(enabled: bool) {
    ENABLED.store(enabled, Ordering::Relaxed);
}

pub fn enabled() -> bool {
    ENABLED.load(Ordering::Relaxed)
}

pub fn native_calls() -> u64 {
    NATIVE_CALLS.load(Ordering::Relaxed)
}

pub fn fallback_calls() -> u64 {
    FALLBACK_CALLS.load(Ordering::Relaxed)
}

pub fn reset_counters() {
    NATIVE_CALLS.store(0, Ordering::Relaxed);
    FALLBACK_CALLS.store(0, Ordering::Relaxed);
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_native_calls() -> u64 {
    native_calls()
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_fallback_calls() -> u64 {
    fallback_calls()
}

pub fn run_cached_block(device: &mut device::Device, phys_address: u64) -> bool {
    #[cfg(all(target_os = "windows", target_arch = "x86_64"))]
    {
        if !enabled() || device.cpu.branch_state.state != device::cpu::State::Step {
            return false;
        }
        run_cached_alu_block(device, phys_address)
    }
    #[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
    {
        let _ = (device, phys_address);
        false
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn run_cached_alu_block(device: &mut device::Device, phys_address: u64) -> bool {
    use device::cache::{icache_fill, icache_hit};

    let line_index = ((phys_address >> 5) & 0x1FF) as usize;
    if !icache_hit(device, line_index, phys_address) {
        icache_fill(device, line_index, phys_address);
    }
    let first = ((phys_address >> 2) & 7) as usize;
    let line = device.memory.icache[line_index];
    let mut instructions = Vec::new();
    for item in first..8 {
        let opcode = line.words[item];
        if !is_supported_alu(opcode) {
            break;
        }
        instructions.push(opcode);
    }
    if instructions.len() < 2 {
        return false;
    }

    for (offset, opcode) in instructions.into_iter().enumerate() {
        device.cpu.gpr[0] = 0;
        device.cpu.pc_phys = phys_address + (offset as u64 * 4);
        dispatch_supported_alu(device, opcode);
        device.cpu.pc += 4;
        device::cop0::add_cycles(device, 1);
        if device.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] > device.cpu.next_event_count {
            device::events::trigger_event(device);
            return true;
        }
    }
    true
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn is_supported_alu(opcode: u32) -> bool {
    if opcode >> 26 == 0 {
        matches!(opcode & 0x3F, 0 | 33 | 35 | 36 | 37 | 38 | 39)
    } else {
        matches!(opcode >> 26, 9 | 13)
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn dispatch_supported_alu(device: &mut device::Device, opcode: u32) {
    match opcode >> 26 {
        0 => match opcode & 0x3F {
            0 => sll(device, opcode),
            33 => addu(device, opcode),
            35 => subu(device, opcode),
            36 => and_(device, opcode),
            37 => bit_or(device, opcode),
            38 => xor(device, opcode),
            39 => nor(device, opcode),
            _ => unreachable!(),
        },
        9 => addiu(device, opcode),
        13 => ori(device, opcode),
        _ => unreachable!(),
    }
}

pub fn install(device: &mut device::Device) {
    device.cpu.instrs[9] = addiu;
    device.cpu.instrs[13] = ori;
    device.cpu.special_instrs[0] = sll;
    device.cpu.special_instrs[33] = addu;
    device.cpu.special_instrs[35] = subu;
    device.cpu.special_instrs[36] = and_;
    device.cpu.special_instrs[37] = bit_or;
    device.cpu.special_instrs[38] = xor;
    device.cpu.special_instrs[39] = nor;
}

#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn addiu(device: &mut device::Device, opcode: u32) {
    FALLBACK_CALLS.fetch_add(1, Ordering::Relaxed);
    device::cpu_instructions::addiu(device, opcode);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
pub fn addiu(device: &mut device::Device, opcode: u32) {
    if !enabled() {
        return device::cpu_instructions::addiu(device, opcode);
    }
    execute(
        device,
        opcode,
        native_addiu(),
        device::cpu_instructions::addiu,
    )
}

#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn sll(device: &mut device::Device, opcode: u32) {
    FALLBACK_CALLS.fetch_add(1, Ordering::Relaxed);
    device::cpu_instructions::sll(device, opcode);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
pub fn sll(device: &mut device::Device, opcode: u32) {
    if !enabled() {
        return device::cpu_instructions::sll(device, opcode);
    }
    execute(device, opcode, native_sll(), device::cpu_instructions::sll)
}

#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn addu(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::addu(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn subu(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::subu(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn and_(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::and(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn bit_or(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::or(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn xor(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::xor(device, opcode);
}
#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn nor(device: &mut device::Device, opcode: u32) {
    device::cpu_instructions::nor(device, opcode);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
macro_rules! native_r_handler {
    ($name:ident, $mode:ident, $fallback:path) => {
        pub fn $name(device: &mut device::Device, opcode: u32) {
            if !enabled() {
                return $fallback(device, opcode);
            }
            execute(device, opcode, native_r_alu(RAlu::$mode), $fallback)
        }
    };
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(addu, Addu, device::cpu_instructions::addu);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(subu, Subu, device::cpu_instructions::subu);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(and_, And, device::cpu_instructions::and);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(bit_or, Or, device::cpu_instructions::or);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(xor, Xor, device::cpu_instructions::xor);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
native_r_handler!(nor, Nor, device::cpu_instructions::nor);

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_set_enabled(enabled: u8) {
    set_enabled(enabled != 0);
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_enabled() -> u8 {
    u8::from(enabled())
}

#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn ori(device: &mut device::Device, opcode: u32) {
    FALLBACK_CALLS.fetch_add(1, Ordering::Relaxed);
    device::cpu_instructions::ori(device, opcode);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
pub fn ori(device: &mut device::Device, opcode: u32) {
    if !enabled() {
        return device::cpu_instructions::ori(device, opcode);
    }

    execute(device, opcode, native_ori(), device::cpu_instructions::ori)
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn execute(
    device: &mut device::Device,
    opcode: u32,
    handler: Result<NativeOri, &'static str>,
    fallback: fn(&mut device::Device, u32),
) {
    match handler {
        Ok(handler) => {
            NATIVE_CALLS.fetch_add(1, Ordering::Relaxed);
            // SAFETY: the code emitter produced a W^X x64 System-ABI function for exactly this
            // Device and opcode signature. The page remains RX for the static code lifetime.
            unsafe { handler(std::ptr::from_mut(device), opcode) };
        }
        Err(_) => {
            FALLBACK_CALLS.fetch_add(1, Ordering::Relaxed);
            fallback(device, opcode);
        }
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
type NativeOri = unsafe extern "system" fn(*mut device::Device, u32);

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
static ORI_CODE: std::sync::OnceLock<Result<ExecutableOri, String>> = std::sync::OnceLock::new();
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
static ADDIU_CODE: std::sync::OnceLock<Result<ExecutableOri, String>> = std::sync::OnceLock::new();
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
static SLL_CODE: std::sync::OnceLock<Result<ExecutableOri, String>> = std::sync::OnceLock::new();
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[derive(Clone, Copy)]
enum RAlu {
    Addu,
    Subu,
    And,
    Or,
    Xor,
    Nor,
}
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
static R_ALU_CODES: [std::sync::OnceLock<Result<ExecutableOri, String>>; 6] =
    [const { std::sync::OnceLock::new() }; 6];

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn native_ori() -> Result<NativeOri, &'static str> {
    match ORI_CODE.get_or_init(|| ExecutableOri::new(emit_ori())) {
        Ok(code) => Ok(code.handler),
        Err(_) => Err("native ori unavailable"),
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn native_addiu() -> Result<NativeOri, &'static str> {
    match ADDIU_CODE.get_or_init(|| ExecutableOri::new(emit_addiu())) {
        Ok(code) => Ok(code.handler),
        Err(_) => Err("native addiu unavailable"),
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn native_sll() -> Result<NativeOri, &'static str> {
    match SLL_CODE.get_or_init(|| ExecutableOri::new(emit_sll())) {
        Ok(code) => Ok(code.handler),
        Err(_) => Err("native sll unavailable"),
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn native_r_alu(mode: RAlu) -> Result<NativeOri, &'static str> {
    let slot = match mode {
        RAlu::Addu => 0,
        RAlu::Subu => 1,
        RAlu::And => 2,
        RAlu::Or => 3,
        RAlu::Xor => 4,
        RAlu::Nor => 5,
    };
    match R_ALU_CODES[slot].get_or_init(|| ExecutableOri::new(emit_r_alu(mode))) {
        Ok(code) => Ok(code.handler),
        Err(_) => Err("native R-ALU unavailable"),
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
struct ExecutableOri {
    memory: *mut std::ffi::c_void,
    handler: NativeOri,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe impl Send for ExecutableOri {}
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe impl Sync for ExecutableOri {}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl ExecutableOri {
    fn new(code: Vec<u8>) -> Result<Self, String> {
        const PAGE_SIZE: usize = 4096;
        let memory = allocate_rw(PAGE_SIZE)?;
        // SAFETY: memory is a writable allocation of PAGE_SIZE bytes.
        unsafe { std::ptr::copy_nonoverlapping(code.as_ptr(), memory.cast(), code.len()) };
        if let Err(error) = protect_rx(memory, PAGE_SIZE) {
            free(memory);
            return Err(error);
        }
        if !flush(memory, code.len()) {
            free(memory);
            return Err("FlushInstructionCache failed".into());
        }
        // SAFETY: flush completed after the final RX transition, and code is an ABI-compatible
        // function generated by emit_ori for the exact NativeOri signature.
        Ok(Self {
            memory,
            handler: unsafe { std::mem::transmute::<*mut std::ffi::c_void, NativeOri>(memory) },
        })
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl Drop for ExecutableOri {
    fn drop(&mut self) {
        free(self.memory);
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_r_alu(mode: RAlu) -> Vec<u8> {
    let gpr_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, gpr);
    let displacement = i32::try_from(gpr_offset).expect("Device gpr offset must fit disp32");

    let mut code = vec![
        0x49, 0x89, 0xCA, // mov r10, rcx
        0x44, 0x8B, 0xDA, // mov r11d, edx
        0x41, 0x8B, 0xC3, // mov eax, r11d
        0xC1, 0xE8, 0x15, // shr eax, 21 (rs)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x49, 0x89, 0xC0, // mov r8, rax
        0x4D, 0x01, 0xD0, // add r8, r10
        0x4D, 0x8B, 0x88, // mov r9, [r8 + gpr_offset]
    ];
    code.extend_from_slice(&displacement.to_le_bytes());
    code.extend_from_slice(&[
        0x41, 0x8B, 0xC3, // mov eax, r11d
        0xC1, 0xE8, 0x10, // shr eax, 16 (rt)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x49, 0x89, 0xC0, // mov r8, rax
        0x4D, 0x01, 0xD0, // add r8, r10
        0x49, 0x8B, 0x80, // mov rax, [r8 + gpr_offset]
    ]);
    code.extend_from_slice(&displacement.to_le_bytes());
    match mode {
        RAlu::Addu => code.extend_from_slice(&[0x41, 0x01, 0xC1, 0x4D, 0x63, 0xC9]),
        RAlu::Subu => code.extend_from_slice(&[0x41, 0x29, 0xC1, 0x4D, 0x63, 0xC9]),
        RAlu::And => code.extend_from_slice(&[0x49, 0x21, 0xC1]),
        RAlu::Or => code.extend_from_slice(&[0x49, 0x09, 0xC1]),
        RAlu::Xor => code.extend_from_slice(&[0x49, 0x31, 0xC1]),
        RAlu::Nor => code.extend_from_slice(&[0x49, 0x09, 0xC1, 0x49, 0xF7, 0xD1]),
    }
    code.extend_from_slice(&[
        0x41, 0x8B, 0xC3, // mov eax, r11d
        0xC1, 0xE8, 0x0B, // shr eax, 11 (rd)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x49, 0x03, 0xC2, // add rax, r10
        0x4C, 0x89, 0x88, // mov [rax + gpr_offset], r9
    ]);
    code.extend_from_slice(&displacement.to_le_bytes());
    code.push(0xC3);
    code
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_sll() -> Vec<u8> {
    let gpr_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, gpr);
    let displacement = i32::try_from(gpr_offset).expect("Device gpr offset must fit disp32");

    let mut code = vec![
        0x49, 0x89, 0xCA, // mov r10, rcx (Device*)
        0x44, 0x8B, 0xDA, // mov r11d, edx (opcode)
        0x41, 0x8B, 0xC3, // mov eax, r11d
        0xC1, 0xE8, 0x10, // shr eax, 16 (rt)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x49, 0x89, 0xC0, // mov r8, rax
        0x4D, 0x01, 0xD0, // add r8, r10
        0x45, 0x8B, 0x88, // mov r9d, [r8 + gpr_offset]
    ];
    code.extend_from_slice(&displacement.to_le_bytes());
    code.extend_from_slice(&[
        0x41, 0x8B, 0xCB, // mov ecx, r11d
        0xC1, 0xE9, 0x06, // shr ecx, 6 (sa)
        0x83, 0xE1, 0x1F, // and ecx, 31
        0x41, 0xD3, 0xE1, // shl r9d, cl
        0x4D, 0x63, 0xC9, // movsxd r9, r9d
        0x41, 0x8B, 0xC3, // mov eax, r11d
        0xC1, 0xE8, 0x0B, // shr eax, 11 (rd)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x49, 0x03, 0xC2, // add rax, r10
        0x4C, 0x89, 0x88, // mov [rax + gpr_offset], r9
    ]);
    code.extend_from_slice(&displacement.to_le_bytes());
    code.push(0xC3);
    code
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_addiu() -> Vec<u8> {
    let gpr_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, gpr);
    let displacement = i32::try_from(gpr_offset).expect("Device gpr offset must fit disp32");

    let mut code = vec![
        0x8B, 0xC2, // mov eax, edx
        0xC1, 0xE8, 0x15, // shr eax, 21 (rs)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x48, 0x03, 0xC1, // add rax, rcx
        0x4C, 0x8B, 0x88, // mov r9, [rax + gpr_offset]
    ];
    code.extend_from_slice(&displacement.to_le_bytes());
    code.extend_from_slice(&[
        0x8B, 0xC2, // mov eax, edx
        0x0F, 0xBF, 0xC0, // movsx eax, ax (sign-extended 16-bit immediate)
        0x41, 0x01, 0xC1, // add r9d, eax (wrapping 32-bit arithmetic)
        0x4D, 0x63, 0xC9, // movsxd r9, r9d (restore 64-bit sign extension)
        0x8B, 0xC2, // mov eax, edx
        0xC1, 0xE8, 0x10, // shr eax, 16
        0x83, 0xE0, 0x1F, // and eax, 31 (rt)
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x48, 0x03, 0xC1, // add rax, rcx
        0x4C, 0x89, 0x88, // mov [rax + gpr_offset], r9
    ]);
    code.extend_from_slice(&displacement.to_le_bytes());
    code.push(0xC3);
    code
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_ori() -> Vec<u8> {
    let gpr_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, gpr);
    let displacement = i32::try_from(gpr_offset).expect("Device gpr offset must fit disp32");

    let mut code = vec![
        0x8B, 0xC2, // mov eax, edx
        0xC1, 0xE8, 0x15, // shr eax, 21 (rs)
        0x83, 0xE0, 0x1F, // and eax, 31
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x48, 0x03, 0xC1, // add rax, rcx
        0x4C, 0x8B, 0x88, // mov r9, [rax + gpr_offset]
    ];
    code.extend_from_slice(&displacement.to_le_bytes());
    code.extend_from_slice(&[
        0x8B, 0xC2, // mov eax, edx
        0x25, 0xFF, 0xFF, 0x00, 0x00, // and eax, 0xffff (imm)
        0x49, 0x09, 0xC1, // or r9, rax
        0x8B, 0xC2, // mov eax, edx
        0xC1, 0xE8, 0x10, // shr eax, 16
        0x83, 0xE0, 0x1F, // and eax, 31 (rt)
        0xC1, 0xE0, 0x03, // shl eax, 3
        0x48, 0x03, 0xC1, // add rax, rcx
        0x4C, 0x89, 0x88, // mov [rax + gpr_offset], r9
    ]);
    code.extend_from_slice(&displacement.to_le_bytes());
    code.push(0xC3);
    code
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const MEM_RESERVE: u32 = 0x2000;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const MEM_COMMIT: u32 = 0x1000;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const MEM_RELEASE: u32 = 0x8000;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const PAGE_READWRITE: u32 = 0x04;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const PAGE_EXECUTE_READ: u32 = 0x20;

#[cfg(all(
    target_os = "windows",
    target_arch = "x86_64",
    not(target_vendor = "uwp")
))]
#[link(name = "kernel32")]
unsafe extern "system" {
    fn VirtualAlloc(
        address: *mut std::ffi::c_void,
        size: usize,
        allocation: u32,
        protection: u32,
    ) -> *mut std::ffi::c_void;
    fn VirtualProtect(
        address: *mut std::ffi::c_void,
        size: usize,
        protection: u32,
        old: *mut u32,
    ) -> i32;
}

#[cfg(all(target_os = "windows", target_arch = "x86_64", target_vendor = "uwp"))]
#[link(name = "windowsapp")]
unsafe extern "system" {
    fn VirtualAllocFromApp(
        address: *mut std::ffi::c_void,
        size: usize,
        allocation: u32,
        protection: u32,
    ) -> *mut std::ffi::c_void;
    fn VirtualProtectFromApp(
        address: *mut std::ffi::c_void,
        size: usize,
        protection: u32,
        old: *mut u32,
    ) -> i32;
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[link(name = "kernel32")]
unsafe extern "system" {
    fn VirtualFree(address: *mut std::ffi::c_void, size: usize, free_type: u32) -> i32;
    fn GetCurrentProcess() -> *mut std::ffi::c_void;
    fn FlushInstructionCache(
        process: *mut std::ffi::c_void,
        base: *const std::ffi::c_void,
        size: usize,
    ) -> i32;
}

#[cfg(all(
    target_os = "windows",
    target_arch = "x86_64",
    not(target_vendor = "uwp")
))]
fn allocate_rw(size: usize) -> Result<*mut std::ffi::c_void, String> {
    // SAFETY: VirtualAlloc is called with a fixed one-page size and standard Windows flags.
    let memory = unsafe {
        VirtualAlloc(
            std::ptr::null_mut(),
            size,
            MEM_RESERVE | MEM_COMMIT,
            PAGE_READWRITE,
        )
    };
    if memory.is_null() {
        Err("VirtualAlloc failed".into())
    } else {
        Ok(memory)
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64", target_vendor = "uwp"))]
fn allocate_rw(size: usize) -> Result<*mut std::ffi::c_void, String> {
    // SAFETY: VirtualAllocFromApp is called with a fixed one-page size and RW protection.
    let memory = unsafe {
        VirtualAllocFromApp(
            std::ptr::null_mut(),
            size,
            MEM_RESERVE | MEM_COMMIT,
            PAGE_READWRITE,
        )
    };
    if memory.is_null() {
        Err("VirtualAllocFromApp failed".into())
    } else {
        Ok(memory)
    }
}

#[cfg(all(
    target_os = "windows",
    target_arch = "x86_64",
    not(target_vendor = "uwp")
))]
fn protect_rx(memory: *mut std::ffi::c_void, size: usize) -> Result<(), String> {
    let mut old = 0;
    // SAFETY: memory is an RW allocation owned by this function.
    if unsafe { VirtualProtect(memory, size, PAGE_EXECUTE_READ, &mut old) } == 0 {
        Err("VirtualProtect failed".into())
    } else if old != PAGE_READWRITE {
        Err(format!("unexpected previous protection {old:#x}"))
    } else {
        Ok(())
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64", target_vendor = "uwp"))]
fn protect_rx(memory: *mut std::ffi::c_void, size: usize) -> Result<(), String> {
    let mut old = 0;
    // SAFETY: memory is an RW allocation owned by this function.
    if unsafe { VirtualProtectFromApp(memory, size, PAGE_EXECUTE_READ, &mut old) } == 0 {
        Err("VirtualProtectFromApp failed".into())
    } else if old != PAGE_READWRITE {
        Err(format!("unexpected previous protection {old:#x}"))
    } else {
        Ok(())
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn flush(memory: *mut std::ffi::c_void, size: usize) -> bool {
    // SAFETY: memory and size describe the generated RX page.
    unsafe { FlushInstructionCache(GetCurrentProcess(), memory.cast_const(), size) != 0 }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn free(memory: *mut std::ffi::c_void) {
    if !memory.is_null() {
        // SAFETY: memory came from VirtualAlloc/VirtualAllocFromApp and is released once.
        let _ = unsafe { VirtualFree(memory, 0, MEM_RELEASE) };
    }
}

#[cfg(all(test, target_os = "windows", target_arch = "x86_64"))]
mod tests {
    use super::*;

    static TEST_LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());

    const ORI_R2_R1_00A5: u32 = (13 << 26) | (1 << 21) | (2 << 16) | 0x00A5;

    #[test]
    fn native_ori_matches_interpreter() {
        let _guard = TEST_LOCK.lock().unwrap();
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
        let _guard = TEST_LOCK.lock().unwrap();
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
        let _guard = TEST_LOCK.lock().unwrap();
        set_enabled(true);
        reset_counters();
        let first: u32 = (13 << 26) | (1 << 21) | 0x00A5;
        let second: u32 = (9 << 26) | (3 << 16) | 5;
        let mut state = device::Device::new(false);
        device::memory::init(&mut state);
        device::rdram::init(&mut state);
        device::cpu::map_instructions(&mut state);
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
        let _guard = TEST_LOCK.lock().unwrap();
        set_enabled(true);
        reset_counters();
        for opcode in [
            (1 << 16) | (2 << 11),
            (1 << 16) | (2 << 11) | (31 << 6),
            (1 << 16) | 0,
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
        let _guard = TEST_LOCK.lock().unwrap();
        set_enabled(true);
        reset_counters();
        let opcodes = [
            (9 << 26) | (1 << 21) | (2 << 16) | 1,
            (13 << 26) | (2 << 21) | (3 << 16) | 0x80,
            (3 << 16) | (4 << 11) | (2 << 6),
            (4 << 21) | (2 << 16) | (5 << 11) | 33,
            (15 << 26) | (6 << 16),
        ];
        let initial = block_device(&opcodes);
        let mut expected = device::Device::new(false);
        let mut actual = device::Device::new(false);
        expected.clone_state(&initial);
        actual.clone_state(&initial);
        device::cpu::map_instructions(&mut expected);
        let line = ((expected.cpu.pc_phys >> 5) & 0x1FF) as usize;
        device::cache::icache_fill(&mut expected, line, 0);
        for (index, opcode) in opcodes[..4].iter().enumerate() {
            expected.cpu.gpr[0] = 0;
            expected.cpu.pc_phys = index as u64 * 4;
            device::cpu::decode_opcode(&expected, *opcode)(&mut expected, *opcode);
            expected.cpu.pc += 4;
            device::cop0::add_cycles(&mut expected, 1);
        }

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
        assert_eq!(native_calls(), 4);
    }

    #[test]
    fn cached_block_stops_on_due_event_after_each_instruction() {
        let _guard = TEST_LOCK.lock().unwrap();
        set_enabled(true);
        reset_counters();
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

    fn block_device(opcodes: &[u32]) -> Box<device::Device> {
        let mut state = device::Device::new(false);
        device::memory::init(&mut state);
        device::rdram::init(&mut state);
        device::cpu::map_instructions(&mut state);
        install(&mut state);
        state.cpu.pc = 0x8000_0000;
        state.cpu.pc_phys = 0;
        state.cpu.gpr[1] = 1;
        for (index, opcode) in opcodes.iter().enumerate() {
            state.rdram.mem[index * 4..index * 4 + 4].copy_from_slice(&opcode.to_ne_bytes());
        }
        state
    }

    #[test]
    fn mapped_special_dispatch_reaches_native_handlers() {
        let _guard = TEST_LOCK.lock().unwrap();
        set_enabled(true);
        reset_counters();
        let mut state = device::Device::new(false);
        device::cpu::map_instructions(&mut state);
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

    #[test]
    fn native_special_alu_family_matches_interpreter() {
        let _guard = TEST_LOCK.lock().unwrap();
        set_enabled(true);
        reset_counters();
        let cases: &[(
            fn(&mut device::Device, u32),
            fn(&mut device::Device, u32),
            u32,
        )] = &[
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
        let _guard = TEST_LOCK.lock().unwrap();
        reset_counters();
        let mut state = device::Device::new(false);
        state.cpu.gpr[1] = 9;

        execute(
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
        let _guard = TEST_LOCK.lock().unwrap();
        set_enabled(true);
        reset_counters();
        for opcode in [
            (9 << 26) | (1 << 21) | (2 << 16) | 1,
            (9 << 26) | (1 << 21) | (2 << 16) | 0xFFFF,
            (9 << 26) | (1 << 21) | 0x8000,
        ] {
            let mut expected = device::Device::new(false);
            let mut actual = device::Device::new(false);
            expected.cpu.gpr[1] = 0xFFFF_FFFF;
            actual.cpu.gpr[1] = 0xFFFF_FFFF;

            device::cpu_instructions::addiu(&mut expected, opcode);
            addiu(&mut actual, opcode);

            assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
        }
        assert_eq!(native_calls(), 3);
        assert_eq!(fallback_calls(), 0);
    }

    #[test]
    fn failed_setup_uses_matching_interpreter_handler() {
        let _guard = TEST_LOCK.lock().unwrap();
        reset_counters();
        let cases: &[(
            fn(&mut device::Device, u32),
            fn(&mut device::Device, u32),
            u32,
        )] = &[
            (
                device::cpu_instructions::ori,
                device::cpu_instructions::ori,
                ORI_R2_R1_00A5,
            ),
            (
                device::cpu_instructions::addiu,
                device::cpu_instructions::addiu,
                (9 << 26) | (1 << 21) | (2 << 16) | 1,
            ),
            (
                device::cpu_instructions::sll,
                device::cpu_instructions::sll,
                (1 << 16) | (2 << 11) | (1 << 6),
            ),
            (
                device::cpu_instructions::addu,
                device::cpu_instructions::addu,
                (1 << 21) | (2 << 16) | (3 << 11) | 33,
            ),
        ];
        for (_, fallback, opcode) in cases {
            let mut state = device::Device::new(false);
            state.cpu.gpr[1] = 0xFFFF_FFFF;
            state.cpu.gpr[2] = 2;
            let mut expected = device::Device::new(false);
            expected.cpu.gpr[1] = state.cpu.gpr[1];
            expected.cpu.gpr[2] = state.cpu.gpr[2];
            fallback(&mut expected, *opcode);
            execute(&mut state, *opcode, Err("injected"), *fallback);
            assert_eq!(state.cpu.gpr, expected.cpu.gpr);
        }
        assert_eq!(native_calls(), 0);
        assert_eq!(fallback_calls(), 4);
    }

    #[test]
    fn disabled_ori_uses_interpreter() {
        let _guard = TEST_LOCK.lock().unwrap();
        set_enabled(false);
        reset_counters();
        let mut state = device::Device::new(false);
        state.cpu.gpr[1] = 7;
        ori(&mut state, ORI_R2_R1_00A5);
        assert_eq!(state.cpu.gpr[2], 7 | 0xA5);
        assert_eq!(native_calls(), 0);
        assert_eq!(fallback_calls(), 0);
    }
}
