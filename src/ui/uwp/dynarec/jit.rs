use crate::device;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};

static ENABLED: AtomicBool = AtomicBool::new(cfg!(target_vendor = "uwp"));
static NATIVE_CALLS: AtomicU64 = AtomicU64::new(0);
static FALLBACK_CALLS: AtomicU64 = AtomicU64::new(0);
static BLOCK_CALLS: AtomicU64 = AtomicU64::new(0);
static COMPILED_BLOCKS: AtomicU64 = AtomicU64::new(0);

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

#[cfg(target_vendor = "uwp")]
pub fn block_calls() -> u64 {
    BLOCK_CALLS.load(Ordering::Relaxed)
}

#[cfg(target_vendor = "uwp")]
pub fn compiled_blocks() -> u64 {
    COMPILED_BLOCKS.load(Ordering::Relaxed)
}

pub fn reset_counters() {
    NATIVE_CALLS.store(0, Ordering::Relaxed);
    FALLBACK_CALLS.store(0, Ordering::Relaxed);
    BLOCK_CALLS.store(0, Ordering::Relaxed);
    COMPILED_BLOCKS.store(0, Ordering::Relaxed);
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

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_block_calls() -> u64 {
    block_calls()
}

#[cfg(target_vendor = "uwp")]
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_dynarec_compiled_blocks() -> u64 {
    compiled_blocks()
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
    let words = device.memory.icache[line_index].words;
    let block_pc = device.cpu.pc;
    let Some(handler) = cached_block(block_pc, phys_address, first, words) else {
        return false;
    };
    let retired = unsafe { handler(std::ptr::from_mut(device)) };
    if retired == 0 {
        return false;
    }
    NATIVE_CALLS.fetch_add(retired, Ordering::Relaxed);
    BLOCK_CALLS.fetch_add(1, Ordering::Relaxed);
    finish_block(device, block_pc, phys_address, retired as usize);
    true
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn finish_block(device: &mut device::Device, block_pc: u64, block_phys: u64, retired: usize) {
    use device::cpu::State;

    device.cpu.pc_phys = block_phys + retired.saturating_sub(1) as u64 * 4;
    match device.cpu.branch_state.state {
        State::Step => device.cpu.pc = block_pc + retired as u64 * 4,
        State::Take => {
            device.cpu.pc += 4;
            device.cpu.branch_state.state = State::DelaySlotTaken;
        }
        State::NotTaken => {
            device.cpu.pc += 4;
            device.cpu.branch_state.state = State::DelaySlotNotTaken;
        }
        State::DelaySlotTaken => {
            device.cpu.pc = device.cpu.branch_state.pc;
            device.cpu.branch_state.state = State::Step;
        }
        State::DelaySlotNotTaken => {
            device.cpu.pc += 4;
            device.cpu.branch_state.state = State::Step;
        }
        State::Discard => {
            device.cpu.pc += 8;
            device.cpu.branch_state.state = State::Step;
        }
        State::Exception => device.cpu.branch_state.state = State::Step,
    }
    if device.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] > device.cpu.next_event_count {
        device::events::trigger_event(device);
    }
}

#[cfg(test)]
fn is_supported_alu(opcode: u32) -> bool {
    classify(opcode).is_some_and(BlockOp::is_inline)
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[derive(Clone, Copy, PartialEq)]
enum BlockOp {
    Addiu,
    Andi,
    Ori,
    Xori,
    Lui,
    Slti,
    Sltiu,
    Sll,
    Addu,
    Subu,
    And,
    Or,
    Xor,
    Nor,
    Lw,
    Sw,
    Cop0,
    J,
    Jal,
    Beq,
    Bne,
    Jr,
    Jalr,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl BlockOp {
    fn is_inline(self) -> bool {
        !matches!(
            self,
            BlockOp::Lw
                | BlockOp::Sw
                | BlockOp::Cop0
                | BlockOp::J
                | BlockOp::Jal
                | BlockOp::Beq
                | BlockOp::Bne
                | BlockOp::Jr
                | BlockOp::Jalr
        )
    }

    fn is_branch(self) -> bool {
        matches!(
            self,
            BlockOp::J | BlockOp::Jal | BlockOp::Beq | BlockOp::Bne | BlockOp::Jr | BlockOp::Jalr
        )
    }
}

#[cfg(test)]
fn classify(opcode: u32) -> Option<BlockOp> {
    supported(opcode)
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn supported(opcode: u32) -> Option<BlockOp> {
    let op = match opcode >> 26 {
        2 => BlockOp::J,
        3 => BlockOp::Jal,
        4 => BlockOp::Beq,
        5 => BlockOp::Bne,
        8 | 9 => BlockOp::Addiu,
        10 => BlockOp::Slti,
        11 => BlockOp::Sltiu,
        12 => BlockOp::Andi,
        13 => BlockOp::Ori,
        14 => BlockOp::Xori,
        15 => BlockOp::Lui,
        16 if matches!((opcode >> 21) & 0x1F, 0 | 4) => BlockOp::Cop0,
        35 => BlockOp::Lw,
        43 => BlockOp::Sw,
        0 => match opcode & 0x3F {
            0 => BlockOp::Sll,
            8 => BlockOp::Jr,
            9 => BlockOp::Jalr,
            33 => BlockOp::Addu,
            35 => BlockOp::Subu,
            36 => BlockOp::And,
            37 => BlockOp::Or,
            38 => BlockOp::Xor,
            39 => BlockOp::Nor,
            _ => return None,
        },
        _ => return None,
    };
    Some(op)
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
type NativeBlock = unsafe extern "system" fn(*mut device::Device) -> u64;

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
struct CachedBlock {
    words: [u32; 8],
    code: ExecutableBlock,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
thread_local! {
    static BLOCK_CACHE: std::cell::RefCell<std::collections::HashMap<(u64, u64), CachedBlock>> =
        std::cell::RefCell::new(std::collections::HashMap::new());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn cached_block(pc: u64, phys_address: u64, first: usize, words: [u32; 8]) -> Option<NativeBlock> {
    let key = (phys_address, pc);
    BLOCK_CACHE.with_borrow_mut(|cache| {
        if let Some(cached) = cache.get(&key) {
            if cached.words == words {
                return Some(cached.code.handler);
            }
        }
        let opcodes = words[first..]
            .iter()
            .copied()
            .map(supported)
            .take_while(|opcode| opcode.is_some())
            .collect::<Vec<_>>();
        if opcodes.len() < 2 {
            return None;
        }
        let mut length = opcodes.len();
        if let Some(branch) = opcodes.iter().position(|op| op.unwrap().is_branch()) {
            if branch + 1 >= length || opcodes[branch + 1].unwrap().is_branch() {
                length = branch;
            } else {
                length = branch + 2;
            }
        }
        if length < 2 {
            return None;
        }
        let mut code = Vec::new();
        emit_block(&mut code, pc, phys_address, &words[first..first + length]);
        let compiled = ExecutableBlock::new(code).ok()?;
        COMPILED_BLOCKS.fetch_add(1, Ordering::Relaxed);
        let handler = compiled.handler;
        if cache.len() >= 4096 {
            cache.clear();
        }
        cache.insert(
            key,
            CachedBlock {
                words,
                code: compiled,
            },
        );
        Some(handler)
    })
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
fn emit_block(code: &mut Vec<u8>, pc: u64, phys_address: u64, words: &[u32]) {
    let gpr_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, gpr);
    let pc_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, pc);
    let pc_phys_offset =
        std::mem::offset_of!(device::Device, cpu) + std::mem::offset_of!(device::cpu::Cpu, pc_phys);
    let count_offset = std::mem::offset_of!(device::Device, cpu)
        + std::mem::offset_of!(device::cpu::Cpu, cop0)
        + std::mem::offset_of!(device::cop0::Cop0, regs)
        + device::cop0::COP0_COUNT_REG * 8;
    let next_event_offset = std::mem::offset_of!(device::Device, cpu)
        + std::mem::offset_of!(device::cpu::Cpu, next_event_count);
    let mut event_exits = Vec::new();
    let mut helper_exits = Vec::new();

    code.extend_from_slice(&[
        0x41, 0x54, // push r12
        0x49, 0x89, 0xCC, // mov r12, rcx
        0x48, 0x83, 0xEC, 0x20, // sub rsp, 32
    ]);
    let mut branch_seen = false;
    for (index, opcode) in words.iter().copied().enumerate() {
        let op = supported(opcode).expect("cached block opcode must be supported");
        let instruction_pc = pc + index as u64 * 4;
        let instruction_phys = phys_address + index as u64 * 4;
        emit_clear_gpr0(code, gpr_offset);
        let can_exit = matches!(op, BlockOp::Lw | BlockOp::Sw | BlockOp::Cop0);
        if !op.is_inline() {
            emit_store_pc(
                code,
                pc_offset,
                pc_phys_offset,
                instruction_pc,
                instruction_phys,
            );
            emit_call(code, helper_for(op), opcode);
            if can_exit {
                emit_helper_exit(code, count_offset, index + 1, &mut helper_exits);
            }
        } else {
            emit_inline_alu(code, op, opcode, gpr_offset);
        }
        emit_add_event(
            code,
            count_offset,
            next_event_offset,
            index + 1,
            &mut event_exits,
        );
        if branch_seen {
            break;
        }
        if op.is_branch() {
            branch_seen = true;
            emit_call(code, block_begin_delay as *const () as usize as u64, 0);
        }
    }
    emit_return(code, words.len() as u32);
    let epilogue = code.len();
    code.extend_from_slice(&[0x48, 0x83, 0xC4, 0x20, 0x41, 0x5C, 0xC3]);
    patch_jumps(code, event_exits, epilogue);
    patch_jumps(code, helper_exits, epilogue);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_inline_alu(code: &mut Vec<u8>, op: BlockOp, opcode: u32, gpr_offset: usize) {
    let rs = ((opcode >> 21) & 0x1F) as usize;
    let rt = ((opcode >> 16) & 0x1F) as usize;
    let rd = ((opcode >> 11) & 0x1F) as usize;
    let sa = ((opcode >> 6) & 0x1F) as u8;
    match op {
        BlockOp::Addiu => {
            emit_load_gpr32(code, rs, gpr_offset);
            code.push(0x05);
            code.extend_from_slice(&((opcode as u16 as i16) as i32).to_le_bytes());
            code.extend_from_slice(&[0x48, 0x63, 0xC0]);
            emit_store_gpr(code, rt, gpr_offset);
        }
        BlockOp::Andi | BlockOp::Ori | BlockOp::Xori => {
            emit_load_gpr64(code, rs, gpr_offset);
            code.push(0xB9); // mov ecx, zero-extended imm16
            code.extend_from_slice(&(opcode as u16 as u32).to_le_bytes());
            code.extend_from_slice(match op {
                BlockOp::Andi => &[0x48, 0x21, 0xC8], // and rax, rcx
                BlockOp::Ori => &[0x48, 0x09, 0xC8],  // or rax, rcx
                _ => &[0x48, 0x31, 0xC8],             // xor rax, rcx
            });
            emit_store_gpr(code, rt, gpr_offset);
        }
        BlockOp::Lui => {
            code.extend_from_slice(&[0xB8]);
            code.extend_from_slice(&((opcode as u16 as u32) << 16).to_le_bytes());
            code.extend_from_slice(&[0x48, 0x63, 0xC0]);
            emit_store_gpr(code, rt, gpr_offset);
        }
        BlockOp::Sll => {
            emit_load_gpr32(code, rt, gpr_offset);
            code.extend_from_slice(&[0xC1, 0xE0, sa]);
            code.extend_from_slice(&[0x48, 0x63, 0xC0]);
            emit_store_gpr(code, rd, gpr_offset);
        }
        BlockOp::Slti
        | BlockOp::Sltiu
        | BlockOp::Addu
        | BlockOp::Subu
        | BlockOp::And
        | BlockOp::Or
        | BlockOp::Xor
        | BlockOp::Nor => {
            emit_load_gpr64(code, rs, gpr_offset);
            let operation = match op {
                BlockOp::Addu => 0x03,
                BlockOp::Subu => 0x2B,
                BlockOp::And => 0x23,
                BlockOp::Or => 0x0B,
                BlockOp::Xor | BlockOp::Slti | BlockOp::Sltiu => 0x33,
                BlockOp::Nor => 0x0B,
                _ => unreachable!(),
            };
            if matches!(op, BlockOp::Slti | BlockOp::Sltiu) {
                emit_compare_immediate(code, op, opcode as u16 as i16, gpr_offset);
                emit_store_gpr(code, rt, gpr_offset);
            } else {
                code.extend_from_slice(&[0x49, operation, 0x84, 0x24]);
                emit_disp32(code, gpr_offset + rt * 8);
                if matches!(op, BlockOp::Addu | BlockOp::Subu) {
                    code.extend_from_slice(&[0x48, 0x63, 0xC0]);
                }
                if op == BlockOp::Nor {
                    code.extend_from_slice(&[0x49, 0xF7, 0xD0]);
                }
                emit_store_gpr(code, rd, gpr_offset);
            }
        }
        _ => unreachable!(),
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_compare_immediate(code: &mut Vec<u8>, op: BlockOp, immediate: i16, _gpr_offset: usize) {
    code.extend_from_slice(&[0x48, 0x81, 0xF8]);
    code.extend_from_slice(&(immediate as i64 as i32).to_le_bytes());
    let setcc = if op == BlockOp::Slti { 0x9C } else { 0x92 };
    code.extend_from_slice(&[0x0F, setcc, 0xC0, 0x0F, 0xB6, 0xC0]);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_clear_gpr0(code: &mut Vec<u8>, gpr_offset: usize) {
    code.extend_from_slice(&[0x49, 0xC7, 0x84, 0x24]);
    emit_disp32(code, gpr_offset);
    code.extend_from_slice(&0u32.to_le_bytes());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_load_gpr32(code: &mut Vec<u8>, register: usize, gpr_offset: usize) {
    if register == 0 {
        code.extend_from_slice(&[0x31, 0xC0]);
    } else {
        code.extend_from_slice(&[0x41, 0x8B, 0x84, 0x24]);
        emit_disp32(code, gpr_offset + register * 8);
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_load_gpr64(code: &mut Vec<u8>, register: usize, gpr_offset: usize) {
    if register == 0 {
        code.extend_from_slice(&[0x48, 0x31, 0xC0]);
    } else {
        code.extend_from_slice(&[0x49, 0x8B, 0x84, 0x24]);
        emit_disp32(code, gpr_offset + register * 8);
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_store_gpr(code: &mut Vec<u8>, register: usize, gpr_offset: usize) {
    if register != 0 {
        code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]);
        emit_disp32(code, gpr_offset + register * 8);
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_store_pc(code: &mut Vec<u8>, pc_offset: usize, phys_offset: usize, pc: u64, phys: u64) {
    for (offset, value) in [(pc_offset, pc), (phys_offset, phys)] {
        code.extend_from_slice(&[0x48, 0xB8]);
        code.extend_from_slice(&value.to_le_bytes());
        code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]);
        emit_disp32(code, offset);
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_call(code: &mut Vec<u8>, address: u64, opcode: u32) {
    code.extend_from_slice(&[0x4C, 0x89, 0xE1]);
    if opcode != 0 {
        code.push(0xBA);
        code.extend_from_slice(&opcode.to_le_bytes());
    }
    code.extend_from_slice(&[0x48, 0xB8]);
    code.extend_from_slice(&address.to_le_bytes());
    code.extend_from_slice(&[0xFF, 0xD0]);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn helper_for(op: BlockOp) -> u64 {
    let address: unsafe extern "system" fn(*mut device::Device, u32) -> u8 = match op {
        BlockOp::Lw => block_lw,
        BlockOp::Sw => block_sw,
        BlockOp::Cop0 => block_cop0,
        BlockOp::J => block_j,
        BlockOp::Jal => block_jal,
        BlockOp::Beq => block_beq,
        BlockOp::Bne => block_bne,
        BlockOp::Jr => block_jr,
        BlockOp::Jalr => block_jalr,
        _ => unreachable!(),
    };
    address as usize as u64
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
macro_rules! block_helper {
    ($name:ident, $handler:path) => {
        unsafe extern "system" fn $name(device: *mut device::Device, opcode: u32) -> u8 {
            let device = unsafe { &mut *device };
            $handler(device, opcode);
            (device.cpu.branch_state.state == device::cpu::State::Exception) as u8
        }
    };
}
block_helper!(block_lw, device::cpu_instructions::lw);
block_helper!(block_sw, device::cpu_instructions::sw);
unsafe extern "system" fn block_cop0(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    device.cpu.cop0.instrs[((opcode >> 21) & 0x1F) as usize](device, opcode);
    (device.cpu.branch_state.state == device::cpu::State::Exception) as u8
}
block_helper!(block_j, device::cpu_instructions::j);
block_helper!(block_jal, device::cpu_instructions::jal);
block_helper!(block_beq, device::cpu_instructions::beq);
block_helper!(block_bne, device::cpu_instructions::bne);
block_helper!(block_jr, device::cpu_instructions::jr);
block_helper!(block_jalr, device::cpu_instructions::jalr);

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn block_begin_delay(device: *mut device::Device, opcode: u32) -> u8 {
    let _ = opcode;
    let device = unsafe { &mut *device };
    match device.cpu.branch_state.state {
        device::cpu::State::Take => {
            device.cpu.pc += 4;
            device.cpu.branch_state.state = device::cpu::State::DelaySlotTaken;
        }
        device::cpu::State::NotTaken => {
            device.cpu.pc += 4;
            device.cpu.branch_state.state = device::cpu::State::DelaySlotNotTaken;
        }
        _ => return 1,
    }
    0
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_add_event(
    code: &mut Vec<u8>,
    count_offset: usize,
    next_offset: usize,
    retired: usize,
    exits: &mut Vec<usize>,
) {
    code.extend_from_slice(&[0x49, 0x83, 0x84, 0x24]);
    emit_disp32(code, count_offset);
    code.push(1);
    code.extend_from_slice(&[0x49, 0x8B, 0x84, 0x24]);
    emit_disp32(code, count_offset);
    code.extend_from_slice(&[0x49, 0x3B, 0x84, 0x24]);
    emit_disp32(code, next_offset);
    // JA above is the strict count > next_event boundary; normal execution jumps over the exit stub.
    code.extend_from_slice(&[0x0F, 0x87]);
    let event_jump = code.len();
    code.extend_from_slice(&0u32.to_le_bytes());
    code.extend_from_slice(&[0xEB, 0x0A]);
    let event_exit = code.len();
    code.push(0xB8);
    code.extend_from_slice(&(retired as u32).to_le_bytes());
    code.push(0xE9);
    exits.push(code.len());
    code.extend_from_slice(&0u32.to_le_bytes());
    let continue_at = code.len();
    let displacement = (event_exit as i64 - (event_jump as i64 + 4)) as i32;
    code[event_jump..event_jump + 4].copy_from_slice(&displacement.to_le_bytes());
    debug_assert_eq!(continue_at - event_exit, 10);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_helper_exit(
    code: &mut Vec<u8>,
    count_offset: usize,
    retired: usize,
    exits: &mut Vec<usize>,
) {
    code.extend_from_slice(&[0x84, 0xC0]);
    emit_conditional_exit_with_cycle(code, count_offset, retired as u32, exits);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_conditional_exit_with_cycle(
    code: &mut Vec<u8>,
    count_offset: usize,
    retired: u32,
    exits: &mut Vec<usize>,
) {
    code.extend_from_slice(&[0x0F, 0x84]);
    let skip = code.len();
    code.extend_from_slice(&0u32.to_le_bytes());
    code.extend_from_slice(&[0x49, 0x83, 0x84, 0x24]);
    emit_disp32(code, count_offset);
    code.push(1);
    code.push(0xB8);
    code.extend_from_slice(&retired.to_le_bytes());
    code.push(0xE9);
    exits.push(code.len());
    code.extend_from_slice(&0u32.to_le_bytes());
    let continue_at = code.len();
    let displacement = (continue_at as i64 - (skip as i64 + 4)) as i32;
    code[skip..skip + 4].copy_from_slice(&displacement.to_le_bytes());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_return(code: &mut Vec<u8>, retired: u32) {
    code.push(0xB8);
    code.extend_from_slice(&retired.to_le_bytes());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn patch_jumps(code: &mut [u8], jumps: Vec<usize>, target: usize) {
    for jump in jumps {
        let displacement = (target as i64 - (jump as i64 + 4)) as i32;
        code[jump..jump + 4].copy_from_slice(&displacement.to_le_bytes());
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_disp32(code: &mut Vec<u8>, offset: usize) {
    let displacement = i32::try_from(offset).expect("Device offset must fit disp32");
    code.extend_from_slice(&displacement.to_le_bytes());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
struct ExecutableBlock {
    memory: *mut std::ffi::c_void,
    handler: NativeBlock,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl ExecutableBlock {
    fn new(code: Vec<u8>) -> Result<Self, String> {
        const PAGE_SIZE: usize = 4096;
        if code.len() > PAGE_SIZE {
            return Err("generated block exceeds one executable page".into());
        }
        let memory = allocate_rw(PAGE_SIZE)?;
        // SAFETY: memory owns one writable page and code cannot exceed it.
        unsafe { std::ptr::copy_nonoverlapping(code.as_ptr(), memory.cast(), code.len()) };
        if let Err(error) = protect_rx(memory, PAGE_SIZE) {
            free(memory);
            return Err(error);
        }
        if !flush(memory, code.len()) {
            free(memory);
            return Err("FlushInstructionCache failed".into());
        }
        Ok(Self {
            memory,
            handler: unsafe { std::mem::transmute::<*mut std::ffi::c_void, NativeBlock>(memory) },
        })
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl Drop for ExecutableBlock {
    fn drop(&mut self) {
        free(self.memory);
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
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
        set_enabled(true);
        reset_counters();
        let opcodes = [
            (9 << 26) | (1 << 21) | (2 << 16) | 1,
            (13 << 26) | (2 << 21) | (3 << 16) | 0x80,
            (3 << 16) | (4 << 11) | (2 << 6),
            (4 << 21) | (2 << 16) | (5 << 11) | 33,
            (16 << 26) | (16 << 21) | (6 << 16),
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
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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
        device::cop0::map_instructions(&mut state);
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
    fn block_expanded_alu_matches_interpreter() {
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
        set_enabled(true);
        reset_counters();
        BLOCK_CACHE.with_borrow_mut(|cache| cache.clear());
        let opcodes = [
            (9 << 26) | (1 << 16) | 0xfffe,
            (12 << 26) | (1 << 21) | (2 << 16) | 0x8000,
            (14 << 26) | (2 << 21) | (3 << 16) | 0xffff,
            (13 << 26) | (3 << 21) | (4 << 16) | 0x8000,
            (15 << 26) | (7 << 16) | 0x8000,
            (10 << 26) | (1 << 21) | (5 << 16) | 0xffff,
            (11 << 26) | (1 << 21) | (6 << 16) | 0xffff,
            (16 << 26) | (16 << 21),
        ];
        let initial = block_device(&opcodes);
        let mut actual = device::Device::new(false);
        let mut expected = device::Device::new(false);
        actual.clone_state(&initial);
        expected.clone_state(&initial);
        device::cache::icache_fill(&mut expected, 0, 0);
        device::cpu::map_instructions(&mut expected);
        run_interpreter_prefix(&mut expected, &opcodes[..7]);

        assert!(run_cached_block(&mut actual, 0));
        assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
    }

    #[test]
    fn block_memory_load_store_matches_interpreter() {
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
        set_enabled(true);
        reset_counters();
        BLOCK_CACHE.with_borrow_mut(|cache| cache.clear());
        let opcodes = [
            (15 << 26) | (1 << 16) | 0x8000,
            (13 << 26) | (1 << 21) | (1 << 16) | 0x0100,
            (43 << 26) | (1 << 21) | (2 << 16),
            (35 << 26) | (1 << 21) | (3 << 16),
            (16 << 26) | (16 << 21),
        ];
        let initial = block_device(&opcodes);
        let mut actual = device::Device::new(false);
        let mut expected = device::Device::new(false);
        actual.clone_state(&initial);
        expected.clone_state(&initial);
        actual.cpu.gpr[2] = 0x89ab_cdef_0123_4567;
        expected.cpu.gpr[2] = actual.cpu.gpr[2];

        device::cache::icache_fill(&mut expected, 0, 0);
        device::cpu::map_instructions(&mut expected);
        run_interpreter_prefix(&mut expected, &opcodes[..4]);
        assert!(run_cached_block(&mut actual, 0));
        assert_eq!(native_calls(), 4);

        assert_eq!(actual.cpu.gpr, expected.cpu.gpr);
        assert!(actual.cpu.branch_state.state == device::cpu::State::Step);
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
    fn block_cache_keeps_virtual_aliases_separate() {
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
        reset_counters();
        BLOCK_CACHE.with_borrow_mut(|cache| cache.clear());
        let mut words = [0; 8];
        words[0] = (9 << 26) | (1 << 16) | 1;
        words[1] = (13 << 26) | (1 << 21) | (2 << 16) | 2;
        words[2] = (16 << 26) | (16 << 21);

        assert!(cached_block(0x8000_0000, 0, 0, words).is_some());
        assert!(cached_block(0x9000_0000, 0, 0, words).is_some());
        assert_eq!(COMPILED_BLOCKS.load(Ordering::Relaxed), 2);
    }

    #[test]
    fn block_cop0_helper_matches_interpreter() {
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
        set_enabled(true);
        reset_counters();
        BLOCK_CACHE.with_borrow_mut(|cache| cache.clear());
        let opcodes = [
            (16 << 26) | (2 << 16) | ((device::cop0::COP0_COUNT_REG as u32) << 11),
            (9 << 26) | (2 << 21) | (3 << 16) | 1,
            (16 << 26) | (16 << 21),
            0,
            0,
        ];
        let initial = block_device(&opcodes);
        let mut actual = device::Device::new(false);
        let mut expected = device::Device::new(false);
        actual.clone_state(&initial);
        expected.clone_state(&initial);
        actual.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] = 10;
        expected.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] = 10;
        actual.cpu.next_event_count = u64::MAX;
        expected.cpu.next_event_count = u64::MAX;
        device::cache::icache_fill(&mut expected, 0, 0);
        device::cpu::map_instructions(&mut expected);
        run_interpreter_prefix(&mut expected, &opcodes[..2]);

        assert!(supported(opcodes[0]).is_some());
        assert!(supported(opcodes[1]).is_some());
        assert!(run_cached_block(&mut actual, 0));
        assert_eq!(native_calls(), 2);
        assert_eq!(actual.cpu.next_event_count, u64::MAX);
        assert_eq!(actual.cpu.gpr[2], expected.cpu.gpr[2]);
        assert_eq!(actual.cpu.gpr[3], expected.cpu.gpr[3]);
    }

    #[test]
    fn block_resets_gpr0_after_load_before_next_instruction() {
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
        set_enabled(true);
        reset_counters();
        BLOCK_CACHE.with_borrow_mut(|cache| cache.clear());
        let opcodes = [
            (15 << 26) | (1 << 16) | 0x8000,
            (13 << 26) | (1 << 21) | (1 << 16) | 0x0100,
            (35 << 26) | (1 << 21),
            (9 << 26) | (3 << 16) | 9,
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
    fn block_memory_fault_keeps_exception_pc_and_cycles() {
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
        set_enabled(true);
        BLOCK_CACHE.with_borrow_mut(|cache| cache.clear());
        let opcodes = [
            (15 << 26) | (1 << 16) | 0xC123,
            (13 << 26) | (1 << 21) | (1 << 16) | 1,
            (35 << 26) | (1 << 21) | (2 << 16),
            (16 << 26) | (16 << 21),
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
    fn block_branch_family_matches_interpreter_delay_slots() {
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
        set_enabled(true);
        let cases = [
            ((2 << 26) | 8, 1, 1),
            ((3 << 26) | 8, 1, 1),
            ((4 << 26) | (1 << 21) | (2 << 16) | 3, 7, 7),
            ((4 << 26) | (1 << 21) | (2 << 16) | 3, 7, 8),
            ((5 << 26) | (1 << 21) | (2 << 16) | 3, 7, 8),
            ((5 << 26) | (1 << 21) | (2 << 16) | 3, 7, 7),
            ((1 << 21) | 8, 1, 1),
            ((1 << 21) | (31 << 11) | 9, 1, 1),
        ];
        for (branch, r1, r2) in cases {
            reset_counters();
            BLOCK_CACHE.with_borrow_mut(|cache| cache.clear());
            let opcodes = [
                0,
                branch,
                (9 << 26) | (3 << 16) | 9,
                (16 << 26) | (16 << 21),
                0,
            ];
            let initial = block_device(&opcodes);
            let mut actual = device::Device::new(false);
            let mut expected = device::Device::new(false);
            actual.clone_state(&initial);
            expected.clone_state(&initial);
            for state in [&mut actual, &mut expected] {
                state.cpu.gpr[1] = if matches!(branch & 0x3F, 8 | 9) {
                    0x8000_0020
                } else {
                    r1
                };
                state.cpu.gpr[2] = r2;
            }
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
    }

    #[test]
    fn block_branch_executes_delay_slot_and_target() {
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
        set_enabled(true);
        reset_counters();
        BLOCK_CACHE.with_borrow_mut(|cache| cache.clear());
        let opcodes = [
            (9 << 26) | (1 << 16) | 7,
            (4 << 26) | (1 << 21) | (1 << 16) | 2,
            (9 << 26) | (2 << 16) | 9,
            (16 << 26) | (16 << 21),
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
                    device.cpu.branch_state.state = device::cpu::State::Step
                }
            }
            device::cop0::add_cycles(device, 1);
        }
    }

    #[test]
    fn mapped_special_dispatch_reaches_native_handlers() {
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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

    #[test]
    fn native_special_alu_family_matches_interpreter() {
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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
        let _guard = TEST_LOCK
            .lock()
            .unwrap_or_else(|poison| poison.into_inner());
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
