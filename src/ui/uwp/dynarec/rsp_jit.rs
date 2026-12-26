// UWP-PORT: RSP x86_64 basic-block dynamic recompiler using Dual-View RW/RX code arena. (D-28)
// Architecture (modeled after `ares` / `parallel-rsp`):
// - Fixed 1,024-entry IMEM dispatch table (`ctx.table[0..1024]`) kept in L1D (`[r15 + rax*8]`).
// - Zero-cost IMEM write epoch guard (`IMEM_WRITE_EPOCH` + 4-qword signature for savestates):
//   99.97% of `rsp_cpu::run` calls (DMEM DMA syncs) enter native x86_64 with zero hashing/memcmp.
// - Per-PC 4-way span-hashed block cache (`[[RspBlockWay; 4]; 1024]`): swapping microcodes or
//   self-patching small IMEM parameter tables only re-binds affected PCs with zero recompilation.
// - Inline x86_64 scalar SU + DMEM (`bswap`/`rol`) + inline SSE2/SSSE3/SSE4.1 vector memory & VU ALU.

use crate::device;
use std::cell::UnsafeCell;
use std::mem::offset_of;
use std::sync::atomic::{AtomicU64, Ordering};

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
use super::arena::{CodeArena, SinglePageCode};

const IMEM_OFFSET: usize = 0x1000;
const IMEM_WORDS: usize = 1024;
const MAX_RSP_BLOCK_INSNS: usize = 64;
const WAYS_PER_PC: usize = 4;
const RSP_ARENA_SIZE: usize = 32 * 1024 * 1024; // 32 MiB Dual-View RW/RX section.
const SAFETY_BLOCK_BUDGET: u32 = 262_144;

static IMEM_WRITE_EPOCH: AtomicU64 = AtomicU64::new(1);
static RSP_JIT_RUNS: AtomicU64 = AtomicU64::new(0);
static RSP_JIT_COMPILES: AtomicU64 = AtomicU64::new(0);
static RSP_INTERP_STEPS: AtomicU64 = AtomicU64::new(0);
static RSP_RCP_CYCLES: AtomicU64 = AtomicU64::new(0);
// Per-burst cost breakdown (rdtsc ticks): whole try_run_jit, inside native enter_fn, native entries, table resets.
static RSP_TSC_TOTAL: AtomicU64 = AtomicU64::new(0);
static RSP_TSC_NATIVE: AtomicU64 = AtomicU64::new(0);
static RSP_ENTERS: AtomicU64 = AtomicU64::new(0);
static RSP_TABLE_RESETS: AtomicU64 = AtomicU64::new(0);
// 1 while the last RSP burst was a computed wait pass, so other SP events skip `wait_event`.
static RSP_WAIT: AtomicU64 = AtomicU64::new(0);

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline(always)]
fn tsc() -> u64 {
    // SAFETY: rdtsc is available on every x86_64 target we run on.
    unsafe { core::arch::x86_64::_rdtsc() }
}

#[inline]
pub fn notify_imem_write() {
    IMEM_WRITE_EPOCH.fetch_add(1, Ordering::Relaxed);
}

/// Live-probe counters: [jit bursts, compiled blocks, IMEM write epoch, interp steps, RCP cycles].
#[unsafe(no_mangle)]
pub extern "C" fn g64_uwp_rsp_jit_counters(out: *mut u64) {
    if out.is_null() {
        return;
    }
    // SAFETY: caller passes 9 writable u64s.
    unsafe {
        *out.add(5) = RSP_TSC_TOTAL.load(Ordering::Relaxed);
        *out.add(6) = RSP_TSC_NATIVE.load(Ordering::Relaxed);
        *out.add(7) = RSP_ENTERS.load(Ordering::Relaxed);
        *out.add(8) = RSP_TABLE_RESETS.load(Ordering::Relaxed);
        *out = RSP_JIT_RUNS.load(Ordering::Relaxed);
        *out.add(1) = RSP_JIT_COMPILES.load(Ordering::Relaxed);
        *out.add(2) = IMEM_WRITE_EPOCH.load(Ordering::Relaxed);
        *out.add(3) = RSP_INTERP_STEPS.load(Ordering::Relaxed);
        *out.add(4) = RSP_RCP_CYCLES.load(Ordering::Relaxed);
    }
}

#[cfg(test)]
pub(super) fn compiled_rsp_blocks() -> u64 {
    RSP_JIT_COMPILES.load(Ordering::Relaxed)
}

#[cfg(test)]
pub(super) fn rsp_native_enters() -> u64 {
    RSP_ENTERS.load(Ordering::Relaxed)
}

#[cfg(test)]
pub(super) fn rsp_jit_runs() -> u64 {
    RSP_JIT_RUNS.load(Ordering::Relaxed)
}

#[cfg(not(all(target_os = "windows", target_arch = "x86_64")))]
pub fn try_run(_device: &mut device::Device) -> Option<u64> {
    None
}

#[cfg(test)]
thread_local! {
    static RSP_DIFF_SHADOW: std::cell::RefCell<Option<Box<device::Device>>> =
        const { std::cell::RefCell::new(None) };
    static RSP_DIFF_ACTIVE: std::cell::Cell<bool> = const { std::cell::Cell::new(false) };
    // Read test switches once: Windows environment lookups otherwise dominate short bursts.
    static NO_RSP_JIT: bool = std::env::var_os("GOPHER64_NO_RSP_JIT").is_some();
    static DIFF_RSP: bool = std::env::var_os("GOPHER64_RSP_DIFF").is_some();
}

// Test-only differential: GOPHER64_RSP_DIFF runs every RSP burst on a cloned device through the
// interpreter and panics on the first burst whose RSP state differs from the JIT result.
#[cfg(all(test, target_os = "windows", target_arch = "x86_64"))]
pub fn try_run(device: &mut device::Device) -> Option<u64> {
    if device.rsp.cpu.sync_point || RSP_DIFF_ACTIVE.get() || NO_RSP_JIT.with(|v| *v) {
        return None;
    }
    if !DIFF_RSP.with(|v| *v) || !super::jit::is_active_for(device) {
        return try_run_jit(device);
    }
    let start_pc = device.rsp.regs2[device::rsp_interface::SP_PC_REG];
    let start_step = device.rsp.cpu.branch_state.state == device::cpu::State::Step;
    let (shadow_cycles, shadow_extra, shadow) = RSP_DIFF_SHADOW.with_borrow_mut(|slot| {
        let shadow = slot.get_or_insert_with(|| device::Device::new(false));
        shadow.clone_state(device);
        RSP_DIFF_ACTIVE.set(true);
        let c = device::rsp_cpu::run(shadow);
        RSP_DIFF_ACTIVE.set(false);
        (c, extra_state(shadow), (shadow.rsp.cpu.gpr, shadow.rsp.regs2, shadow.rsp.cpu.vpr.map(|x| unsafe { std::mem::transmute::<_, u128>(x) }), shadow.rsp.mem.clone(), shadow.rsp.cpu.cycle_counter))
    });
    let cycles = try_run_jit(device);
    let jit = (device.rsp.cpu.gpr, device.rsp.regs2, device.rsp.cpu.vpr.map(|x| unsafe { std::mem::transmute::<_, u128>(x) }), device.rsp.mem.clone(), device.rsp.cpu.cycle_counter);
    let jit_extra = extra_state(device);
    if jit_extra != shadow_extra {
        panic!("RSP DIFF extra start_pc=0x{start_pc:03x} start_step={start_step} jit={jit_extra:x?} interp={shadow_extra:x?}");
    }
    if cycles != Some(shadow_cycles) || jit.0 != shadow.0 || jit.1 != shadow.1 || jit.2 != shadow.2 || jit.3 != shadow.3 {
        let gpr_diff: Vec<_> = (0..32).filter(|&i| jit.0[i] != shadow.0[i]).map(|i| (i, jit.0[i], shadow.0[i])).collect();
        let mem_diff = jit.3.iter().zip(shadow.3.iter()).position(|(a, b)| a != b);
        let vpr_diff: Vec<_> = (0..32).filter(|&i| jit.2[i] != shadow.2[i]).collect();
        panic!("{}", format!(
            "RSP DIFF start_pc=0x{start_pc:03x} start_step={start_step} jit_pc=0x{:03x} interp_pc=0x{:03x} cycles jit={cycles:?} interp={shadow_cycles} rcp jit={} interp={} regs2 jit={:x?} interp={:x?} gpr(i,jit,interp)={gpr_diff:x?} vpr={vpr_diff:?} first_mem_diff={mem_diff:x?}",
            jit.1[0], shadow.1[0], jit.4, shadow.4, jit.1, shadow.1
        ) + &format!(" words={:08x?}", (start_pc as usize / 4..(jit.1[0].max(shadow.1[0]) as usize / 4 + 2)).map(|i| device.rsp.cpu.instructions[i & 0x3FF].opcode).collect::<Vec<_>>())
        );
    }
    cycles
}

#[cfg(all(test, target_os = "windows", target_arch = "x86_64"))]
fn extra_state(d: &device::Device) -> (Vec<u64>, [u32; 8], [u32; 8], Vec<u32>) {
    let c = &d.rsp.cpu;
    let flags = vec![
        (c.last_instruction_type == device::rsp_cpu::InstructionType::Vu) as u64,
        (c.instruction_type == device::rsp_cpu::InstructionType::Vu) as u64,
        c.pipeline_full as u64,
        (c.branch_state.state == device::cpu::State::Step) as u64,
        c.branch_state.pc as u64,
        c.broken as u64,
        c.sync_point as u64,
        d.rsp.pending_status as u64,
        d.rsp.run_after_dma as u64,
        d.rsp.last_status_value.map_or(u64::MAX, u64::from),
    ];
    let ev: Vec<u32> = d.cpu.events.iter().map(|e| if e.enabled { e.count as u32 } else { 0 }).collect();
    let mut regs = [0u32; 8];
    regs.copy_from_slice(&d.rsp.regs[..8]);
    let mut dpc = [0u32; 8];
    dpc.copy_from_slice(&d.rdp.regs_dpc[..8]);
    (flags, regs, dpc, ev)
}

#[cfg(all(not(test), target_os = "windows", target_arch = "x86_64"))]
pub fn try_run(device: &mut device::Device) -> Option<u64> {
    try_run_jit(device)
}

/// One pass of the Perfect Dark semaphore wait, computed without entering native code:
/// `L: bltz n, exit; mfc0 v, SP_SEMAPHORE; bnez v, L; addi n, n, -1`.
/// A failed read ends the burst, so each pass starts at the `bnez` and costs one SP event.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn semaphore_poll(device: &mut device::Device) -> Option<u64> {
    const SEMAPHORE: usize = device::rsp_interface::SP_SEMAPHORE_REG;
    if device.rsp.regs[SEMAPHORE] != 1 {
        return None;
    }
    let cpu = &mut device.rsp.cpu;
    let pc = device.rsp.regs2[device::rsp_interface::SP_PC_REG];
    let at = ((pc & 0xFFC) >> 2) as usize;
    if !(2..IMEM_WORDS - 1).contains(&at) {
        return None;
    }
    let bnez = cpu.instructions[at].opcode;
    if bnez & 0xFC1F_FFFF != 0x1400_FFFD {
        return None;
    }
    let value = (bnez >> 21) & 31;
    let count = (cpu.instructions[at + 1].opcode >> 21) & 31;
    let matches = value != 0
        && count != 0
        && value != count
        && cpu.instructions[at + 1].opcode == 0x2000_FFFF | (count << 21) | (count << 16)
        && cpu.instructions[at - 1].opcode == 0x4000_3800 | (value << 16)
        && cpu.instructions[at - 2].opcode & 0xFFFF_0000 == 0x0400_0000 | (count << 21);
    // The last pass, the first one and a pending dual issue take the normal path.
    if !matches
        || cpu.gpr[value as usize] != 1
        || (cpu.gpr[count as usize] as i32) < 1
        || cpu.branch_state.state != device::cpu::State::Step
        || cpu.last_instruction_type != device::rsp_cpu::InstructionType::Su
        || cpu.pipeline_full
    {
        return None;
    }
    cpu.gpr[0] = 0;
    cpu.gpr[count as usize] -= 1;
    cpu.branch_state.pc = pc - 8;
    cpu.instruction_type = device::rsp_cpu::InstructionType::Su;
    cpu.broken = false;
    cpu.running = false;
    cpu.sync_point = true;
    cpu.cycle_counter = 6; // four scalar instructions, plus two for mfc0
    RSP_JIT_RUNS.fetch_add(1, Ordering::Relaxed);
    RSP_RCP_CYCLES.fetch_add(6, Ordering::Relaxed);
    Some(9)
}

/// RSP state at the start of a burst that may be one pass of a register wait.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[derive(Clone, Copy, PartialEq)]
struct SpinState {
    gpr: [u32; 32],
    pc: u32,
    branch_pc: u32,
    in_slot: bool,
    epoch: u64,
    // SP_STATUS, DMA_FULL, DMA_BUSY, then DPC START, END, CURRENT, STATUS and the freeze flag.
    polled: [u32; 8],
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[derive(Clone, Copy)]
struct Spin {
    state: SpinState,
    cycles: u64,
    sp_last: Option<u32>,
    rdp_last: u32,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
thread_local! {
    static SPIN: std::cell::Cell<Option<Spin>> = const { std::cell::Cell::new(None) };
}

/// `mfc0` from a register whose read changes nothing but the poll detector.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn is_poll_read(opcode: u32) -> bool {
    opcode & 0xFFE0_0000 == 0x4000_0000 && matches!((opcode >> 11) & 31, 4..=6 | 8..=11)
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn spin_state(device: &device::Device) -> Option<SpinState> {
    let cpu = &device.rsp.cpu;
    let pc = device.rsp.regs2[device::rsp_interface::SP_PC_REG] & 0xFFC;
    let in_slot = match cpu.branch_state.state {
        device::cpu::State::Step => {
            if !is_poll_read(cpu.instructions[(pc >> 2) as usize].opcode) {
                return None;
            }
            false
        }
        device::cpu::State::DelaySlotTaken => true,
        _ => return None,
    };
    if cpu.last_instruction_type != device::rsp_cpu::InstructionType::Su || cpu.pipeline_full {
        return None;
    }
    let (sp, dpc) = (&device.rsp.regs, &device.rdp.regs_dpc);
    Some(SpinState {
        gpr: cpu.gpr,
        pc,
        branch_pc: cpu.branch_state.pc,
        in_slot,
        epoch: IMEM_WRITE_EPOCH.load(Ordering::Relaxed),
        polled: [sp[4], sp[5], sp[6], dpc[0], dpc[1], dpc[2], dpc[3], u32::from(device.rdp.wait_frozen)],
    })
}

/// Cycles of one burst that only goes around the wait loop containing `state.pc`, or None when the
/// loop touches anything besides scalar registers. Leaving the loop and coming back costs more.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn spin_loop_cycles(device: &device::Device, state: &SpinState) -> Option<u64> {
    let op = |i: usize| device.rsp.cpu.instructions[i].opcode;
    let is_branch = |o: u32| matches!(o >> 26, 4..=7) || (o >> 26 == 1 && (o >> 16) & 31 <= 1);
    let at = (state.pc >> 2) as usize;
    let branch = if state.in_slot { at.checked_sub(1)? } else { (at..at + 8).find(|&i| i < IMEM_WORDS && is_branch(op(i)))? };
    if branch + 1 >= IMEM_WORDS || !is_branch(op(branch)) {
        return None;
    }
    let first = usize::try_from(branch as i32 + 1 + i32::from(op(branch) as i16)).ok()?;
    if first >= branch || first > at || branch - first > 8 || (state.in_slot && first + 1 != branch) {
        return None;
    }
    let mut cycles = if state.in_slot { 0 } else { 3 }; // the read that ends the burst rewinds
    for i in first..=branch + 1 {
        let o = op(i);
        let pure = i == branch
            || is_poll_read(o)
            || matches!(o >> 26, 8..=15)
            || (o >> 26 == 0 && matches!(o & 63, 0 | 2 | 3 | 4 | 6 | 7 | 32..=39 | 42 | 43));
        if !pure {
            return None;
        }
        cycles += if is_poll_read(o) { 3 } else { 1 };
    }
    Some(cycles)
}

/// Remembers a burst that ended exactly where it started: until a polled register changes, every
/// following burst repeats it.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn learn_spin(device: &device::Device, start: &SpinState) {
    let cpu = &device.rsp.cpu;
    let cycles = cpu.cycle_counter;
    if !cpu.sync_point || cpu.broken || cycles > 40 || device.rsp.pending_status != 0 {
        return;
    }
    if spin_state(device).as_ref() != Some(start) {
        return;
    }
    // Three cycles: a single read that ended the burst at once (DPC_CURRENT while frozen).
    let single_read = !start.in_slot && cycles == 3;
    if single_read || spin_loop_cycles(device, start) == Some(cycles) {
        SPIN.set(Some(Spin {
            state: *start,
            cycles,
            sp_last: device.rsp.last_status_value,
            rdp_last: device.rdp.last_status_value,
        }));
    }
}

/// One more pass of the remembered register wait.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn spin_poll(device: &mut device::Device) -> Option<u64> {
    SPIN.with(|slot| {
        // SAFETY: the cell is only written by `learn_spin` and `SPIN.set` on this thread.
        let spin = unsafe { (*slot.as_ptr()).as_ref()? };
        if device.rsp.regs2[device::rsp_interface::SP_PC_REG] != spin.state.pc
            || spin_state(device).as_ref() != Some(&spin.state)
        {
            return None;
        }
        device.rsp.last_status_value = spin.sp_last;
        device.rdp.last_status_value = spin.rdp_last;
        let cpu = &mut device.rsp.cpu;
        cpu.broken = false;
        cpu.running = false;
        cpu.sync_point = true;
        cpu.cycle_counter = spin.cycles;
        RSP_JIT_RUNS.fetch_add(1, Ordering::Relaxed);
        RSP_RCP_CYCLES.fetch_add(spin.cycles, Ordering::Relaxed);
        Some(spin.cycles * 3 / 2)
    })
}

/// The next RSP burst, when it is only another pass of a known wait.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn wait_pass(device: &mut device::Device) -> Option<u64> {
    #[cfg(test)]
    {
        static OFF: std::sync::LazyLock<bool> =
            std::sync::LazyLock::new(|| std::env::var_os("GOPHER64_OLD_SEMAPHORE_POLL").is_some());
        if *OFF {
            return None;
        }
    }
    semaphore_poll(device).or_else(|| spin_poll(device))
}

/// Logs which bursts dominate the RSP, from one burst in 61 (D-43).
#[cfg(target_vendor = "uwp")]
fn profile_burst(device: &device::Device, start_pc: u32) {
    #[derive(PartialEq, Clone, Copy)]
    struct Key {
        start: u32,
        end: u32,
        cycles: u64,
        dpc: u32,
        frozen: bool,
    }
    thread_local! {
        static SEEN: std::cell::RefCell<(u32, Vec<(Key, u32)>)> = const { std::cell::RefCell::new((0, Vec::new())) };
    }
    let key = Key {
        start: start_pc,
        end: device.rsp.regs2[device::rsp_interface::SP_PC_REG],
        cycles: device.rsp.cpu.cycle_counter.min(64),
        dpc: device.rdp.regs_dpc[device::rdp::DPC_STATUS_REG],
        frozen: device.rdp.wait_frozen,
    };
    SEEN.with_borrow_mut(|(samples, seen)| {
        if let Some(entry) = seen.iter_mut().find(|entry| entry.0 == key) {
            entry.1 += 1;
        } else if seen.len() < 256 {
            seen.push((key, 1));
        }
        *samples += 1;
        if *samples < 32768 {
            return;
        }
        seen.sort_by_key(|entry| std::cmp::Reverse(entry.1));
        let mut line = format!("rsp-bursts: samples={samples}");
        for (key, count) in seen.iter().take(6) {
            let at = (key.end >> 2) as usize;
            let words: Vec<String> = (at.saturating_sub(3)..(at + 4).min(IMEM_WORDS))
                .map(|i| format!("{:08x}", device.rsp.cpu.instructions[i].opcode))
                .collect();
            line += &format!(
                " [{count} {:03x}>{:03x} cyc={} dpc={:x} frozen={} {}]",
                key.start, key.end, key.cycles, key.dpc, u8::from(key.frozen), words.join(" ")
            );
        }
        crate::ui::uwp::entry::log(&line);
        *samples = 0;
        seen.clear();
    });
}

/// Handles a due SP event that is only another pass of a known wait, exactly as
/// `trigger_event` would at COUNT `now`. Returns the next deadline, or 0 to take the normal exit.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn wait_event(device: *mut device::Device, now: u64) -> u64 {
    use device::rsp_interface::{SP_STATUS_HALT, SP_STATUS_REG};
    // Private in sp_interface.
    const SP_STATUS_SSTEP: u32 = 1 << 5;
    const DMA_BUSY: usize = 6;
    // SAFETY: called from generated code, which holds no other reference to the device.
    let device = unsafe { &mut *device };
    if device.rsp.regs[SP_STATUS_REG] & (SP_STATUS_HALT | SP_STATUS_SSTEP) != 0
        || device.rsp.regs[DMA_BUSY] != 0
        || device.rsp.pending_status != 0
        || device.rsp.cpu.broken
    {
        return 0;
    }
    // As in do_task, which also runs when this returns 0.
    device.rsp.last_status_value = None;
    device.rdp.last_status_value = 0;
    let Some(cycles) = wait_pass(device) else {
        return 0;
    };
    device.cpu.cop0.regs[device::cop0::COP0_COUNT_REG] = now;
    device.cpu.events[device::events::EVENT_TYPE_SP].enabled = false;
    device::events::create_event(device, device::events::EVENT_TYPE_SP, cycles);
    device.cpu.next_event_count
}

/// Called by VR4300 blocks when an event is due (r12 = device, r13 = COUNT, r14 = deadline).
/// Returns with ZF set and a new r14 when the block may continue. Clobbers only rax and rcx.
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[unsafe(naked)]
pub(super) unsafe extern "system" fn event_tick() {
    core::arch::naked_asm!(
        "cmp qword ptr [rip + {waiting}], 1",
        "jne 2f",
        "cmp qword ptr [r12 + {next_event}], {sp}",
        "jne 2f",
        "push rdx",
        "push r8",
        "push r9",
        "push r10",
        "push r11",
        "sub rsp, 32",
        "mov rcx, r12",
        "mov rdx, r13",
        "call {handler}",
        "add rsp, 32",
        "pop r11",
        "pop r10",
        "pop r9",
        "pop r8",
        "pop rdx",
        "test rax, rax",
        "je 3f",
        "mov r14, rax",
        "xor eax, eax",
        "2:",
        "ret",
        "3:",
        "or eax, 1",
        "ret",
        next_event = const offset_of!(device::Device, cpu) + offset_of!(device::cpu::Cpu, next_event),
        sp = const device::events::EVENT_TYPE_SP,
        waiting = sym RSP_WAIT,
        handler = sym wait_event,
    )
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn try_run_jit(device: &mut device::Device) -> Option<u64> {
    // SSTEP enters with sync_point set. The interpreter executes one instruction before testing it.
    if device.rsp.cpu.sync_point || !super::jit::is_active_for(device) {
        return None;
    }

    let wait = wait_pass(device);
    RSP_WAIT.store(u64::from(wait.is_some()), Ordering::Relaxed);
    if wait.is_some() {
        return wait;
    }
    let spin_start = spin_state(device);
    #[cfg(target_vendor = "uwp")]
    let start_pc = device.rsp.regs2[device::rsp_interface::SP_PC_REG];

    // Sample the two TSC intervals together; keep burst, entry and guest cycle counts exact.
    let burst = RSP_JIT_RUNS.fetch_add(1, Ordering::Relaxed);
    #[cfg(test)]
    static STRIDE: std::sync::LazyLock<u64> = std::sync::LazyLock::new(|| {
        if std::env::var_os("GOPHER64_FULL_RSP_TIMING").is_some() { 1 } else { 61 }
    });
    #[cfg(test)]
    let stride = *STRIDE;
    #[cfg(not(test))]
    let stride = 61;
    let sample = burst.is_multiple_of(stride);
    let t0 = if sample { tsc() } else { 0 };

    device.rsp.cpu.broken = false;
    device.rsp.cpu.cycle_counter = 0;
    device.rsp.cpu.running = true;

    while !device.rsp.cpu.sync_point
        && !device.rsp.cpu.broken
        && device.rsp.cpu.branch_state.state != device::cpu::State::Step
    {
        step_rsp_one_interp(device);
    }

    if !device.rsp.cpu.sync_point && !device.rsp.cpu.broken {
        RSP_CACHE.with(|cell| {
            // SAFETY: single-threaded per-thread RSP execution; `compile_rsp_block_on_demand`
            // accesses `self` exclusively through `ctx.owner_cache` while inside `enter_fn`.
            let cache = unsafe { &mut *cell.get() };
            cache.run_loop(device, if sample { stride } else { 0 });
        });
    }

    device.rsp.cpu.running = false;
    if let Some(start) = &spin_start {
        learn_spin(device, start);
    }
    RSP_RCP_CYCLES.fetch_add(device.rsp.cpu.cycle_counter, Ordering::Relaxed);
    if sample {
        #[cfg(target_vendor = "uwp")]
        profile_burst(device, start_pc);
        RSP_TSC_TOTAL.fetch_add(tsc().wrapping_sub(t0).wrapping_mul(stride), Ordering::Relaxed);
    }
    Some((device.rsp.cpu.cycle_counter as f64 * 1.5) as u64)
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[cfg(test)]
pub(super) fn clear_rsp_cache() {
    RSP_JIT_RUNS.store(0, Ordering::Relaxed);
    RSP_JIT_COMPILES.store(0, Ordering::Relaxed);
    IMEM_WRITE_EPOCH.fetch_add(1, Ordering::Relaxed);
    RSP_CACHE.with(|cell| unsafe { (&mut *cell.get()).clear() });
}

// --- Exact 1-instruction interpreter step for rare delay-slot edge cases ---

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn step_rsp_one_interp(device: &mut device::Device) {
    RSP_INTERP_STEPS.fetch_add(1, Ordering::Relaxed);
    device.rsp.cpu.gpr[0] = 0;
    let sp_pc = device.rsp.regs2[device::rsp_interface::SP_PC_REG];
    let instruction = device.rsp.cpu.instructions[((sp_pc & 0xFFF) >> 2) as usize];
    device.rsp.cpu.instruction_type = instruction.instruction_type;
    (instruction.func)(device, instruction.opcode);
    device.rsp.cpu.gpr[0] = 0;

    match device.rsp.cpu.branch_state.state {
        device::cpu::State::Step => {
            device.rsp.regs2[device::rsp_interface::SP_PC_REG] = sp_pc.wrapping_add(4);
            if device.rsp.cpu.broken {
                return;
            }
        }
        device::cpu::State::Take => {
            device.rsp.regs2[device::rsp_interface::SP_PC_REG] = sp_pc.wrapping_add(4);
            device.rsp.cpu.branch_state.state = device::cpu::State::DelaySlotTaken;
        }
        device::cpu::State::NotTaken => {
            device.rsp.regs2[device::rsp_interface::SP_PC_REG] = sp_pc.wrapping_add(4);
            device.rsp.cpu.branch_state.state = device::cpu::State::DelaySlotNotTaken;
        }
        device::cpu::State::DelaySlotTaken => {
            device.rsp.regs2[device::rsp_interface::SP_PC_REG] = device.rsp.cpu.branch_state.pc;
            device.rsp.cpu.branch_state.state = device::cpu::State::Step;
            if device.rsp.cpu.broken {
                return;
            }
        }
        device::cpu::State::DelaySlotNotTaken => {
            device.rsp.regs2[device::rsp_interface::SP_PC_REG] = sp_pc.wrapping_add(4);
            device.rsp.cpu.branch_state.state = device::cpu::State::Step;
            if device.rsp.cpu.broken {
                return;
            }
        }
        device::cpu::State::Discard => {
            device.rsp.regs2[device::rsp_interface::SP_PC_REG] = sp_pc.wrapping_add(8);
            device.rsp.cpu.branch_state.state = device::cpu::State::Step;
        }
        device::cpu::State::Exception => panic!("rsp exception"),
        device::cpu::State::TakeAddressError | device::cpu::State::DelaySlotAddressError => {
            unreachable!() // VR4300-only states
        }
    }
    device.rsp.regs2[device::rsp_interface::SP_PC_REG] &= 0xFFC;

    if device.rsp.cpu.instruction_type == device.rsp.cpu.last_instruction_type {
        device.rsp.cpu.cycle_counter += 1;
        device.rsp.cpu.pipeline_full = false;
    } else {
        device.rsp.cpu.last_instruction_type = device.rsp.cpu.instruction_type;
        if device.rsp.cpu.pipeline_full {
            device.rsp.cpu.cycle_counter += 1;
            device.rsp.cpu.pipeline_full = false;
        } else {
            device.rsp.cpu.pipeline_full = true;
        }
    }
}

// --- Struct Offsets ---

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_GPR_OFF: usize = offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, gpr);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_VPR_OFF: usize = offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, vpr);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_SHUFFLE_OFF: usize = offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, shuffle);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_VCOL_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, vcol)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_VCOH_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, vcoh)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_VCCL_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, vccl)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_ACCH_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, acch)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_ACCM_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, accm)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_ACCL_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, accl)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_MEM_OFF: i32 =
    (offset_of!(device::Device, rsp) + offset_of!(device::rsp_interface::Rsp, mem)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_CYCLE_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, cycle_counter)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_BROKEN_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, broken)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_SYNC_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, sync_point)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const RSP_BRANCH_PC_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, cpu)
    + offset_of!(device::rsp_cpu::Cpu, branch_state)
    + offset_of!(device::rsp_cpu::BranchState, pc)) as i32;
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const SP_PC_OFF: i32 = (offset_of!(device::Device, rsp)
    + offset_of!(device::rsp_interface::Rsp, regs2)
    + device::rsp_interface::SP_PC_REG * 4) as i32;

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
const fn gpr_disp(reg: usize) -> i32 {
    (RSP_GPR_OFF + reg * 4) as i32
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
const fn vpr_disp(reg: usize) -> i32 {
    (RSP_VPR_OFF + reg * 16) as i32
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
const fn shuffle_disp(ve: usize) -> i32 {
    (RSP_SHUFFLE_OFF + ve * 16) as i32
}

// --- Dispatch Context & Per-PC 4-Way Block Cache ---

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
type RspTrampolineFn = unsafe extern "system" fn(
    device: *mut device::Device,
    ctx: *mut RspDispatchCtx,
    init_state2: u32,
) -> u32;

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const CTX_COMPILE_FN_OFF: i32 = (IMEM_WORDS * 8) as i32; // 8192
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const CTX_EXIT_RX_OFF: i32 = (IMEM_WORDS * 8 + 8) as i32; // 8200
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
const CTX_BSWAP128_OFF: i32 = (IMEM_WORDS * 8 + 32) as i32; // 8224

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[repr(C)]
struct RspDispatchCtx {
    table: [usize; IMEM_WORDS],    // 0..8192
    compile_fn: usize,             // 8192
    exit_rx: usize,                // 8200
    owner_cache: *mut RspJitCache, // 8208
    _pad: usize,                   // 8216
    bswap128: [u8; 16],            // 8224: [15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0]
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[derive(Clone, Copy)]
struct RspBlockWay {
    rx_addr: usize,
    span_hash: u64,
    first_op: u32,
    last_op: u32,
    span_len: u8,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl RspBlockWay {
    const EMPTY: Self = Self {
        rx_addr: 0,
        span_hash: 0,
        first_op: 0,
        last_op: 0,
        span_len: 0,
    };
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
struct RspTrampoline {
    _page: SinglePageCode<RspTrampolineFn>,
    enter_fn: RspTrampolineFn,
    compile_stub_rx: usize,
    exit_rx: usize,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
struct RspJitCache {
    arena: CodeArena,
    trampoline: Option<RspTrampoline>,
    ctx: Box<RspDispatchCtx>,
    ways: Box<[[RspBlockWay; WAYS_PER_PC]; IMEM_WORDS]>,
    way_cursor: Box<[u8; IMEM_WORDS]>,
    bound_imem_epoch: u64,
    bound_quick_sig: [u64; 4],
    scratch_code: Vec<u8>,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
thread_local! {
    static RSP_CACHE: UnsafeCell<RspJitCache> = UnsafeCell::new(RspJitCache::new());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn imem_quick_sig(device: &device::Device) -> [u64; 4] {
    let base = unsafe { device.rsp.mem.as_ptr().add(IMEM_OFFSET).cast::<u64>() };
    unsafe {
        [
            base.read_unaligned(),
            base.add(128).read_unaligned(),
            base.add(256).read_unaligned(),
            base.add(384).read_unaligned(),
        ]
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn hash_opcode_span(
    instrs: &[device::rsp_cpu::Instructions; IMEM_WORDS],
    start_idx: usize,
    span_len: usize,
) -> (u64, u32, u32) {
    let mut h: u64 = 0xCBF2_9CE4_8422_2325 ^ (span_len as u64);
    let first = instrs[start_idx & 0x3FF].opcode;
    let last = instrs[(start_idx + span_len - 1) & 0x3FF].opcode;
    for k in 0..span_len {
        let op = instrs[(start_idx + k) & 0x3FF].opcode;
        h = (h ^ u64::from(op)).wrapping_mul(0x1000_0000_01B3);
    }
    (h, first, last)
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn build_trampoline() -> Option<RspTrampoline> {
    let mut code = Vec::with_capacity(160);

    // Prologue: 5 pushes (40B) + ret_addr (8B) = 48B; `sub rsp, 48` -> 96B (16-byte aligned!)
    code.extend_from_slice(&[
        0x41, 0x54, // push r12
        0x41, 0x55, // push r13
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x53, // push rbx
        0x48, 0x83, 0xEC, 0x30, // sub rsp, 48
        0x49, 0x89, 0xCC, // mov r12, rcx (device)
        0x49, 0x89, 0xD7, // mov r15, rdx (ctx)
        0x45, 0x89, 0xC6, // mov r14d, r8d (init_state2)
    ]);
    code.push(0xBB);
    code.extend_from_slice(&SAFETY_BLOCK_BUDGET.to_le_bytes());
    code.extend_from_slice(&[0x4D, 0x8B, 0xAC, 0x24]);
    code.extend_from_slice(&RSP_CYCLE_OFF.to_le_bytes());
    code.extend_from_slice(&[0x41, 0x8B, 0x84, 0x24]);
    code.extend_from_slice(&SP_PC_OFF.to_le_bytes());
    code.extend_from_slice(&[0xC1, 0xE8, 0x02]);
    code.extend_from_slice(&[0x25, 0xFF, 0x03, 0x00, 0x00]);
    code.extend_from_slice(&[0x41, 0xFF, 0x24, 0xC7]); // jmp qword ptr [r15 + rax*8]

    while !code.len().is_multiple_of(16) {
        code.push(0xCC);
    }
    let compile_off = code.len();
    code.extend_from_slice(&[0x4D, 0x89, 0xAC, 0x24]);
    code.extend_from_slice(&RSP_CYCLE_OFF.to_le_bytes());
    code.extend_from_slice(&[
        0x41, 0x89, 0xC0, // mov r8d, eax
        0x4C, 0x89, 0xFA, // mov rdx, r15
        0x4C, 0x89, 0xE1, // mov rcx, r12
        0x41, 0xFF, 0x97, // call qword ptr [r15 + CTX_COMPILE_FN_OFF]
    ]);
    code.extend_from_slice(&CTX_COMPILE_FN_OFF.to_le_bytes());
    code.extend_from_slice(&[0xFF, 0xE0]); // jmp rax

    while !code.len().is_multiple_of(16) {
        code.push(0xCC);
    }
    let exit_off = code.len();
    code.extend_from_slice(&[0x4D, 0x89, 0xAC, 0x24]);
    code.extend_from_slice(&RSP_CYCLE_OFF.to_le_bytes());
    code.extend_from_slice(&[
        0x44, 0x89, 0xF0, // mov eax, r14d
        0x48, 0x83, 0xC4, 0x30, // add rsp, 48
        0x5B, // pop rbx
        0x41, 0x5F, // pop r15
        0x41, 0x5E, // pop r14
        0x41, 0x5D, // pop r13
        0x41, 0x5C, // pop r12
        0xC3, // ret
    ]);

    let page = SinglePageCode::<RspTrampolineFn>::new(&code).ok()?;
    let enter_fn = page.handler;
    let base = enter_fn as usize;
    Some(RspTrampoline {
        _page: page,
        enter_fn,
        compile_stub_rx: base + compile_off,
        exit_rx: base + exit_off,
    })
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
impl RspJitCache {
    fn new() -> Self {
        let tramp = build_trampoline();
        let stub_rx = tramp.as_ref().map_or(0, |t| t.compile_stub_rx);
        let exit_rx = tramp.as_ref().map_or(0, |t| t.exit_rx);
        Self {
            arena: CodeArena::with_dual_view_size(RSP_ARENA_SIZE),
            trampoline: tramp,
            ctx: Box::new(RspDispatchCtx {
                table: [stub_rx; IMEM_WORDS],
                compile_fn: resolve_or_compile_rsp_block as *const () as usize,
                exit_rx,
                owner_cache: std::ptr::null_mut(),
                _pad: 0,
                bswap128: [15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0],
            }),
            ways: vec![[RspBlockWay::EMPTY; WAYS_PER_PC]; IMEM_WORDS]
                .into_boxed_slice()
                .try_into()
                .unwrap_or_else(|_| unreachable!()),
            way_cursor: vec![0u8; IMEM_WORDS]
                .into_boxed_slice()
                .try_into()
                .unwrap_or_else(|_| unreachable!()),
            bound_imem_epoch: 0,
            bound_quick_sig: [0; 4],
            scratch_code: Vec::with_capacity(2048),
        }
    }

    fn reset_all(&mut self, stub_rx: usize) {
        self.ctx.table.fill(stub_rx);
        self.ways.fill([RspBlockWay::EMPTY; WAYS_PER_PC]);
        self.way_cursor.fill(0);
        self.bound_imem_epoch = 0;
        self.arena.record_capacity_flush();
    }

    #[cfg(test)]
    fn clear(&mut self) {
        let stub_rx = self.trampoline.as_ref().map_or(0, |t| t.compile_stub_rx);
        self.ctx.table.fill(stub_rx);
        self.ways.fill([RspBlockWay::EMPTY; WAYS_PER_PC]);
        self.way_cursor.fill(0);
        self.bound_imem_epoch = 0;
        self.arena.clear();
    }

    fn resolve_or_compile(&mut self, device: &device::Device, start_idx: usize) -> usize {
        let Some(tramp) = &self.trampoline else {
            return 0;
        };
        let stub_rx = tramp.compile_stub_rx;
        let exit_rx = tramp.exit_rx;
        let idx = start_idx & 0x3FF;
        let instrs = &device.rsp.cpu.instructions;
        let cur_first = instrs[idx].opcode;

        // 1. Check 4-way per-PC cache first (handles microcode swaps & partial IMEM edits with 0 compiles!)
        for way in &self.ways[idx] {
            if way.rx_addr != 0 && way.first_op == cur_first {
                let len = way.span_len as usize;
                let last = instrs[(idx + len - 1) & 0x3FF].opcode;
                if last == way.last_op {
                    let (h, _, _) = hash_opcode_span(instrs, idx, len);
                    if h == way.span_hash {
                        self.ctx.table[idx] = way.rx_addr;
                        return way.rx_addr;
                    }
                }
            }
        }

        // 2. Cache miss: compile new basic block from `instrs` starting at `idx`.
        if self.arena.is_full() {
            self.reset_all(stub_rx);
        }

        self.scratch_code.clear();
        let span_len = emit_rsp_block(&mut self.scratch_code, instrs, idx);

        let Ok(rx_ptr) = self.arena.publish(&self.scratch_code) else {
            self.reset_all(stub_rx);
            return exit_rx;
        };

        RSP_JIT_COMPILES.fetch_add(1, Ordering::Relaxed);
        let rx_addr = rx_ptr as usize;
        let (span_hash, first_op, last_op) = hash_opcode_span(instrs, idx, span_len);
        let way_slot = (self.way_cursor[idx] as usize) & (WAYS_PER_PC - 1);
        self.way_cursor[idx] = self.way_cursor[idx].wrapping_add(1);
        self.ways[idx][way_slot] = RspBlockWay {
            rx_addr,
            span_hash,
            first_op,
            last_op,
            span_len: span_len as u8,
        };
        self.ctx.table[idx] = rx_addr;
        rx_addr
    }

    #[inline]
    fn run_loop(&mut self, device: &mut device::Device, weight: u64) {
        let Some(tramp) = &self.trampoline else {
            while !device.rsp.cpu.sync_point && !device.rsp.cpu.broken {
                step_rsp_one_interp(device);
            }
            return;
        };
        let enter_fn = tramp.enter_fn;
        let stub_rx = tramp.compile_stub_rx;

        let cur_epoch = IMEM_WRITE_EPOCH.load(Ordering::Relaxed);
        let cur_sig = imem_quick_sig(device);
        if cur_epoch != self.bound_imem_epoch || cur_sig != self.bound_quick_sig {
            // IMEM changed (microcode DMA swap or savestate load): reset active table to lazy resolver.
            self.ctx.table.fill(stub_rx);
            RSP_TABLE_RESETS.fetch_add(1, Ordering::Relaxed);
            self.bound_imem_epoch = cur_epoch;
            self.bound_quick_sig = cur_sig;
        }

        let self_ptr: *mut RspJitCache = self;
        self.ctx.owner_cache = self_ptr;

        while !device.rsp.cpu.sync_point && !device.rsp.cpu.broken {
            if device.rsp.cpu.branch_state.state != device::cpu::State::Step {
                step_rsp_one_interp(device);
                continue;
            }
            let ctx_ptr: *mut RspDispatchCtx = &mut *self.ctx;
            let init_state2 = u32::from(
                device.rsp.cpu.last_instruction_type == device::rsp_cpu::InstructionType::Vu,
            ) | (u32::from(device.rsp.cpu.pipeline_full) << 1);

            let te = if weight != 0 { tsc() } else { 0 };
            let out_state2 = unsafe { enter_fn(device, ctx_ptr, init_state2) };
            if weight != 0 {
                RSP_TSC_NATIVE.fetch_add(tsc().wrapping_sub(te).wrapping_mul(weight), Ordering::Relaxed);
            }
            RSP_ENTERS.fetch_add(1, Ordering::Relaxed);

            device.rsp.cpu.last_instruction_type = if (out_state2 & 1) != 0 {
                device::rsp_cpu::InstructionType::Vu
            } else {
                device::rsp_cpu::InstructionType::Su
            };
            device.rsp.cpu.pipeline_full = (out_state2 & 2) != 0;
            device.rsp.cpu.instruction_type = if device.rsp.cpu.broken {
                device::rsp_cpu::InstructionType::Su
            } else {
                device.rsp.cpu.last_instruction_type
            };
            device.rsp.cpu.gpr[0] = 0;
        }
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn resolve_or_compile_rsp_block(
    device: *mut device::Device,
    ctx: *mut RspDispatchCtx,
    idx: u32,
) -> usize {
    let ctx_ref = unsafe { &mut *ctx };
    let cache = unsafe { &mut *ctx_ref.owner_cache };
    let dev_ref = unsafe { &*device };
    cache.resolve_or_compile(dev_ref, idx as usize)
}

// --- Win64 `extern "system"` Helpers for Cold/Rare Ops ---

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
macro_rules! rsp_wrap {
    ($wrap_name:ident, $path:path) => {
        unsafe extern "system" fn $wrap_name(device: *mut device::Device, opcode: u32) {
            unsafe { $path(&mut *device, opcode) };
        }
    };
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn wrap_mfc0(device: *mut device::Device, opcode: u32) {
    let dev = unsafe { &mut *device };
    (dev.rsp.cpu.cop0_instrs[0])(dev, opcode);
    dev.rsp.cpu.gpr[0] = 0;
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn wrap_mtc0(device: *mut device::Device, opcode: u32) {
    let dev = unsafe { &mut *device };
    (dev.rsp.cpu.cop0_instrs[4])(dev, opcode);
    dev.rsp.cpu.gpr[0] = 0;
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn wrap_mfc2(device: *mut device::Device, opcode: u32) {
    let dev = unsafe { &mut *device };
    device::rsp_su_instructions::mfc2(dev, opcode);
    dev.rsp.cpu.gpr[0] = 0;
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn wrap_cfc2(device: *mut device::Device, opcode: u32) {
    let dev = unsafe { &mut *device };
    device::rsp_su_instructions::cfc2(dev, opcode);
    dev.rsp.cpu.gpr[0] = 0;
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn wrap_lh_slow(device: *mut device::Device, opcode: u32) {
    let dev = unsafe { &mut *device };
    device::rsp_su_instructions::lh(dev, opcode);
    dev.rsp.cpu.gpr[0] = 0;
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn wrap_lhu_slow(device: *mut device::Device, opcode: u32) {
    let dev = unsafe { &mut *device };
    device::rsp_su_instructions::lhu(dev, opcode);
    dev.rsp.cpu.gpr[0] = 0;
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn wrap_lw_slow(device: *mut device::Device, opcode: u32) {
    let dev = unsafe { &mut *device };
    device::rsp_su_instructions::lw(dev, opcode);
    dev.rsp.cpu.gpr[0] = 0;
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn wrap_step_one(device: *mut device::Device, state2: u32) -> u32 {
    let dev = unsafe { &mut *device };
    dev.rsp.cpu.last_instruction_type = if (state2 & 1) != 0 {
        device::rsp_cpu::InstructionType::Vu
    } else {
        device::rsp_cpu::InstructionType::Su
    };
    dev.rsp.cpu.pipeline_full = (state2 & 2) != 0;
    step_rsp_one_interp(dev);
    u32::from(dev.rsp.cpu.last_instruction_type == device::rsp_cpu::InstructionType::Vu)
        | (u32::from(dev.rsp.cpu.pipeline_full) << 1)
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_sh_slow, device::rsp_su_instructions::sh);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_sw_slow, device::rsp_su_instructions::sw);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_mtc2, device::rsp_su_instructions::mtc2);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_ctc2, device::rsp_su_instructions::ctc2);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_su_reserved, device::rsp_su_instructions::reserved);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(
    wrap_special_reserved,
    device::rsp_su_instructions::special_reserved
);

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_lsv, device::rsp_su_instructions::lsv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_llv, device::rsp_su_instructions::llv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_ldv, device::rsp_su_instructions::ldv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_lqv, device::rsp_su_instructions::lqv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_lrv, device::rsp_su_instructions::lrv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_lpv, device::rsp_su_instructions::lpv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_luv, device::rsp_su_instructions::luv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_lhv, device::rsp_su_instructions::lhv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_lfv, device::rsp_su_instructions::lfv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_ltv, device::rsp_su_instructions::ltv);

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_ssv, device::rsp_su_instructions::ssv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_slv, device::rsp_su_instructions::slv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_sdv, device::rsp_su_instructions::sdv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_sqv, device::rsp_su_instructions::sqv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_srv, device::rsp_su_instructions::srv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_spv, device::rsp_su_instructions::spv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_suv, device::rsp_su_instructions::suv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_shv, device::rsp_su_instructions::shv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_sfv, device::rsp_su_instructions::sfv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_swv, device::rsp_su_instructions::swv);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_stv, device::rsp_su_instructions::stv);

// Cold scalar/special VU ops
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vrndp, device::rsp_vu_instructions::vrndp);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vmulq, device::rsp_vu_instructions::vmulq);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vmacu, device::rsp_vu_instructions::vmacu);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vrndn, device::rsp_vu_instructions::vrndn);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vmacq, device::rsp_vu_instructions::vmacq);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vlt, device::rsp_vu_instructions::vlt);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_veq, device::rsp_vu_instructions::veq);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vne, device::rsp_vu_instructions::vne);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vge, device::rsp_vu_instructions::vge);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vcl, device::rsp_vu_instructions::vcl);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vch, device::rsp_vu_instructions::vch);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vcr, device::rsp_vu_instructions::vcr);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vrcp, device::rsp_vu_instructions::vrcp);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vrcpl, device::rsp_vu_instructions::vrcpl);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vrcph, device::rsp_vu_instructions::vrcph);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vmov, device::rsp_vu_instructions::vmov);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vrsq, device::rsp_vu_instructions::vrsq);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vrsql, device::rsp_vu_instructions::vrsql);
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
rsp_wrap!(wrap_vrsqh, device::rsp_vu_instructions::vrsqh);

// --- Inline XMM (`xmm0..xmm5`, caller-saved on Win64) & Scalar Emitter Helpers ---

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn xmm_load(code: &mut Vec<u8>, x: u8, disp: i32) {
    debug_assert!(x < 8);
    code.extend_from_slice(&[0xF3, 0x41, 0x0F, 0x6F, 0x84 | (x << 3), 0x24]);
    code.extend_from_slice(&disp.to_le_bytes());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn xmm_store(code: &mut Vec<u8>, x: u8, disp: i32) {
    debug_assert!(x < 8);
    code.extend_from_slice(&[0xF3, 0x41, 0x0F, 0x7F, 0x84 | (x << 3), 0x24]);
    code.extend_from_slice(&disp.to_le_bytes());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn xmm_op(code: &mut Vec<u8>, op: u8, dst: u8, src: u8) {
    debug_assert!(dst < 8 && src < 8);
    code.extend_from_slice(&[0x66, 0x0F, op, 0xC0 | (dst << 3) | src]);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn xmm_mov(code: &mut Vec<u8>, dst: u8, src: u8) {
    xmm_op(code, 0x6F, dst, src);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn xmm_zero(code: &mut Vec<u8>, x: u8) {
    xmm_op(code, 0xEF, x, x);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn xmm_ones(code: &mut Vec<u8>, x: u8) {
    xmm_op(code, 0x75, x, x);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn xmm_srlw(code: &mut Vec<u8>, x: u8, imm: u8) {
    code.extend_from_slice(&[0x66, 0x0F, 0x71, 0xD0 | x, imm]);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn xmm_sraw(code: &mut Vec<u8>, x: u8, imm: u8) {
    code.extend_from_slice(&[0x66, 0x0F, 0x71, 0xE0 | x, imm]);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn xmm_sllw(code: &mut Vec<u8>, x: u8, imm: u8) {
    code.extend_from_slice(&[0x66, 0x0F, 0x71, 0xF0 | x, imm]);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn xmm_pblendvb(code: &mut Vec<u8>, dst: u8, src: u8) {
    // SSE4.1 `pblendvb dst, src, <xmm0>`: where byte MSB of xmm0 == 1, picks `src`, else `dst`.
    debug_assert!(dst < 8 && src < 8);
    code.extend_from_slice(&[0x66, 0x0F, 0x38, 0x10, 0xC0 | (dst << 3) | src]);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn emit_load_vte(code: &mut Vec<u8>, dst: u8, tmp: u8, vt: usize, ve: usize) {
    xmm_load(code, dst, vpr_disp(vt));
    if ve >= 2 {
        xmm_load(code, tmp, shuffle_disp(ve));
        code.extend_from_slice(&[0x66, 0x0F, 0x38, 0x00, 0xC0 | (dst << 3) | tmp]); // pshufb dst, tmp
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn is_vu_opcode(opcode: u32) -> bool {
    (opcode >> 26) == 18 && ((opcode >> 21) & 0x1F) >= 16
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn is_branch_or_break_or_cop0(opcode: u32) -> bool {
    match opcode >> 26 {
        0 => {
            matches!(opcode & 0x3F, 8 | 9 | 13)
                || !matches!(opcode & 0x3F, 0 | 2 | 3 | 4 | 6 | 7 | 32..=39 | 42 | 43)
        }
        1..=7 | 16 => true,
        _ => false,
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn is_safe_delay_slot(opcode: u32) -> bool {
    if is_branch_or_break_or_cop0(opcode) {
        return false;
    }
    match opcode >> 26 {
        0 | 8..=15 | 32 | 33 | 35 | 36 | 37 | 39 | 40 | 41 | 43 => true,
        18 => matches!((opcode >> 21) & 0x1F, 0 | 2 | 4 | 6 | 16..=31),
        50 | 58 => ((opcode >> 11) & 0x1F) <= 11,
        _ => false,
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_load_gpr32_eax(code: &mut Vec<u8>, reg: usize) {
    if reg == 0 {
        code.extend_from_slice(&[0x31, 0xC0]);
    } else {
        code.extend_from_slice(&[0x41, 0x8B, 0x84, 0x24]);
        code.extend_from_slice(&gpr_disp(reg).to_le_bytes());
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_load_gpr32_ecx(code: &mut Vec<u8>, reg: usize) {
    if reg == 0 {
        code.extend_from_slice(&[0x31, 0xC9]);
    } else {
        code.extend_from_slice(&[0x41, 0x8B, 0x8C, 0x24]);
        code.extend_from_slice(&gpr_disp(reg).to_le_bytes());
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_store_gpr32_eax(code: &mut Vec<u8>, reg: usize) {
    if reg != 0 {
        code.extend_from_slice(&[0x41, 0x89, 0x84, 0x24]);
        code.extend_from_slice(&gpr_disp(reg).to_le_bytes());
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_call_wrap(
    code: &mut Vec<u8>,
    func: unsafe extern "system" fn(*mut device::Device, u32),
    opcode: u32,
) {
    code.extend_from_slice(&[0x4C, 0x89, 0xE1]); // mov rcx, r12
    code.push(0xBA); // mov edx, opcode
    code.extend_from_slice(&opcode.to_le_bytes());
    code.extend_from_slice(&[0x48, 0xB8]); // mov rax, imm64
    code.extend_from_slice(&(func as *const () as usize as u64).to_le_bytes());
    code.extend_from_slice(&[0xFF, 0xD0]); // call rax
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
#[inline]
fn voffset_bytes(opcode: u32, shift: u32) -> i32 {
    let raw = (opcode & 0x7F) as u8;
    let soffset = (((raw << 1) & 0x80) | raw) as i8;
    i32::from(soffset) << shift
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_straight_line_op(code: &mut Vec<u8>, opcode: u32, slow_stubs: &mut Vec<SlowMemStub>) {
    let rs = ((opcode >> 21) & 0x1F) as usize;
    let rt = ((opcode >> 16) & 0x1F) as usize;
    let rd = ((opcode >> 11) & 0x1F) as usize;
    let sa = ((opcode >> 6) & 0x1F) as u8;
    let imm_u16 = opcode as u16;
    let imm_se32 = imm_u16 as i16 as i32;

    match opcode >> 26 {
        0 => match opcode & 0x3F {
            0 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rt);
                    if sa != 0 {
                        code.extend_from_slice(&[0xC1, 0xE0, sa]);
                    }
                    emit_store_gpr32_eax(code, rd);
                }
            }
            2 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rt);
                    if sa != 0 {
                        code.extend_from_slice(&[0xC1, 0xE8, sa]);
                    }
                    emit_store_gpr32_eax(code, rd);
                }
            }
            3 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rt);
                    if sa != 0 {
                        code.extend_from_slice(&[0xC1, 0xF8, sa]);
                    }
                    emit_store_gpr32_eax(code, rd);
                }
            }
            4 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rt);
                    emit_load_gpr32_ecx(code, rs);
                    code.extend_from_slice(&[0xD3, 0xE0]);
                    emit_store_gpr32_eax(code, rd);
                }
            }
            6 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rt);
                    emit_load_gpr32_ecx(code, rs);
                    code.extend_from_slice(&[0xD3, 0xE8]);
                    emit_store_gpr32_eax(code, rd);
                }
            }
            7 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rt);
                    emit_load_gpr32_ecx(code, rs);
                    code.extend_from_slice(&[0xD3, 0xF8]);
                    emit_store_gpr32_eax(code, rd);
                }
            }
            32 | 33 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rs);
                    if rt != 0 {
                        code.extend_from_slice(&[0x41, 0x03, 0x84, 0x24]);
                        code.extend_from_slice(&gpr_disp(rt).to_le_bytes());
                    }
                    emit_store_gpr32_eax(code, rd);
                }
            }
            34 | 35 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rs);
                    if rt != 0 {
                        code.extend_from_slice(&[0x41, 0x2B, 0x84, 0x24]);
                        code.extend_from_slice(&gpr_disp(rt).to_le_bytes());
                    }
                    emit_store_gpr32_eax(code, rd);
                }
            }
            36 => {
                if rd != 0 {
                    if rs == 0 || rt == 0 {
                        code.extend_from_slice(&[0x31, 0xC0]);
                    } else {
                        emit_load_gpr32_eax(code, rs);
                        code.extend_from_slice(&[0x41, 0x23, 0x84, 0x24]);
                        code.extend_from_slice(&gpr_disp(rt).to_le_bytes());
                    }
                    emit_store_gpr32_eax(code, rd);
                }
            }
            37 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rs);
                    if rt != 0 {
                        code.extend_from_slice(&[0x41, 0x0B, 0x84, 0x24]);
                        code.extend_from_slice(&gpr_disp(rt).to_le_bytes());
                    }
                    emit_store_gpr32_eax(code, rd);
                }
            }
            38 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rs);
                    if rt != 0 {
                        code.extend_from_slice(&[0x41, 0x33, 0x84, 0x24]);
                        code.extend_from_slice(&gpr_disp(rt).to_le_bytes());
                    }
                    emit_store_gpr32_eax(code, rd);
                }
            }
            39 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rs);
                    if rt != 0 {
                        code.extend_from_slice(&[0x41, 0x0B, 0x84, 0x24]);
                        code.extend_from_slice(&gpr_disp(rt).to_le_bytes());
                    }
                    code.extend_from_slice(&[0xF7, 0xD0]);
                    emit_store_gpr32_eax(code, rd);
                }
            }
            42 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rs);
                    emit_load_gpr32_ecx(code, rt);
                    code.extend_from_slice(&[0x39, 0xC8, 0x0F, 0x9C, 0xC0, 0x0F, 0xB6, 0xC0]);
                    emit_store_gpr32_eax(code, rd);
                }
            }
            43 => {
                if rd != 0 {
                    emit_load_gpr32_eax(code, rs);
                    emit_load_gpr32_ecx(code, rt);
                    code.extend_from_slice(&[0x39, 0xC8, 0x0F, 0x92, 0xC0, 0x0F, 0xB6, 0xC0]);
                    emit_store_gpr32_eax(code, rd);
                }
            }
            _ => emit_call_wrap(code, wrap_special_reserved, opcode),
        },
        8 | 9 => {
            if rt != 0 {
                if rs == 0 {
                    code.push(0xB8);
                    code.extend_from_slice(&(imm_se32 as u32).to_le_bytes());
                } else {
                    emit_load_gpr32_eax(code, rs);
                    if imm_se32 != 0 {
                        code.push(0x05);
                        code.extend_from_slice(&(imm_se32 as u32).to_le_bytes());
                    }
                }
                emit_store_gpr32_eax(code, rt);
            }
        }
        10 => {
            if rt != 0 {
                emit_load_gpr32_eax(code, rs);
                code.push(0x3D);
                code.extend_from_slice(&(imm_se32 as u32).to_le_bytes());
                code.extend_from_slice(&[0x0F, 0x9C, 0xC0, 0x0F, 0xB6, 0xC0]);
                emit_store_gpr32_eax(code, rt);
            }
        }
        11 => {
            if rt != 0 {
                emit_load_gpr32_eax(code, rs);
                code.push(0x3D);
                code.extend_from_slice(&(imm_se32 as u32).to_le_bytes());
                code.extend_from_slice(&[0x0F, 0x92, 0xC0, 0x0F, 0xB6, 0xC0]);
                emit_store_gpr32_eax(code, rt);
            }
        }
        12 => {
            if rt != 0 {
                if rs == 0 || imm_u16 == 0 {
                    code.extend_from_slice(&[0x31, 0xC0]);
                } else {
                    emit_load_gpr32_eax(code, rs);
                    code.push(0x25);
                    code.extend_from_slice(&u32::from(imm_u16).to_le_bytes());
                }
                emit_store_gpr32_eax(code, rt);
            }
        }
        13 => {
            if rt != 0 {
                if rs == 0 {
                    code.push(0xB8);
                    code.extend_from_slice(&u32::from(imm_u16).to_le_bytes());
                } else {
                    emit_load_gpr32_eax(code, rs);
                    if imm_u16 != 0 {
                        code.push(0x0D);
                        code.extend_from_slice(&u32::from(imm_u16).to_le_bytes());
                    }
                }
                emit_store_gpr32_eax(code, rt);
            }
        }
        14 => {
            if rt != 0 {
                emit_load_gpr32_eax(code, rs);
                if imm_u16 != 0 {
                    code.push(0x35);
                    code.extend_from_slice(&u32::from(imm_u16).to_le_bytes());
                }
                emit_store_gpr32_eax(code, rt);
            }
        }
        15 => {
            if rt != 0 {
                code.extend_from_slice(&[0x41, 0xC7, 0x84, 0x24]);
                code.extend_from_slice(&gpr_disp(rt).to_le_bytes());
                code.extend_from_slice(&(u32::from(imm_u16) << 16).to_le_bytes());
            }
        }
        32 => {
            if rt != 0 {
                emit_dmem_addr_eax(code, rs, imm_se32);
                code.extend_from_slice(&[0x41, 0x0F, 0xBE, 0x84, 0x04]);
                code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
                emit_store_gpr32_eax(code, rt);
            }
        }
        36 => {
            if rt != 0 {
                emit_dmem_addr_eax(code, rs, imm_se32);
                code.extend_from_slice(&[0x41, 0x0F, 0xB6, 0x84, 0x04]);
                code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
                emit_store_gpr32_eax(code, rt);
            }
        }
        33 | 37 => {
            if rt != 0 {
                let signed = (opcode >> 26) == 33;
                emit_dmem_addr_eax(code, rs, imm_se32);
                code.extend_from_slice(&[0x3D, 0xFE, 0x0F, 0x00, 0x00]);
                let ja_disp = push_jcc_placeholder(code, 0x87);
                code.extend_from_slice(&[0x41, 0x0F, 0xB7, 0x84, 0x04]);
                code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
                code.extend_from_slice(&[0x66, 0xC1, 0xC0, 0x08]);
                if signed {
                    code.extend_from_slice(&[0x0F, 0xBF, 0xC0]);
                }
                emit_store_gpr32_eax(code, rt);
                slow_stubs.push(SlowMemStub {
                    jcc_disp_pos: ja_disp,
                    resume_pos: code.len(),
                    func: if signed { wrap_lh_slow } else { wrap_lhu_slow },
                    opcode,
                });
            }
        }
        35 | 39 => {
            if rt != 0 {
                emit_dmem_addr_eax(code, rs, imm_se32);
                code.extend_from_slice(&[0x3D, 0xFC, 0x0F, 0x00, 0x00]);
                let ja_disp = push_jcc_placeholder(code, 0x87);
                code.extend_from_slice(&[0x41, 0x8B, 0x84, 0x04]);
                code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
                code.extend_from_slice(&[0x0F, 0xC8]);
                emit_store_gpr32_eax(code, rt);
                slow_stubs.push(SlowMemStub {
                    jcc_disp_pos: ja_disp,
                    resume_pos: code.len(),
                    func: wrap_lw_slow,
                    opcode,
                });
            }
        }
        40 => {
            emit_dmem_addr_eax(code, rs, imm_se32);
            emit_load_gpr32_ecx(code, rt);
            code.extend_from_slice(&[0x41, 0x88, 0x8C, 0x04]);
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
        }
        41 => {
            emit_dmem_addr_eax(code, rs, imm_se32);
            code.extend_from_slice(&[0x3D, 0xFE, 0x0F, 0x00, 0x00]);
            let ja_disp = push_jcc_placeholder(code, 0x87);
            emit_load_gpr32_ecx(code, rt);
            code.extend_from_slice(&[0x66, 0xC1, 0xC1, 0x08]);
            code.extend_from_slice(&[0x66, 0x41, 0x89, 0x8C, 0x04]);
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            slow_stubs.push(SlowMemStub {
                jcc_disp_pos: ja_disp,
                resume_pos: code.len(),
                func: wrap_sh_slow,
                opcode,
            });
        }
        43 => {
            emit_dmem_addr_eax(code, rs, imm_se32);
            code.extend_from_slice(&[0x3D, 0xFC, 0x0F, 0x00, 0x00]);
            let ja_disp = push_jcc_placeholder(code, 0x87);
            emit_load_gpr32_ecx(code, rt);
            code.extend_from_slice(&[0x0F, 0xC9]);
            code.extend_from_slice(&[0x41, 0x89, 0x8C, 0x04]);
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            slow_stubs.push(SlowMemStub {
                jcc_disp_pos: ja_disp,
                resume_pos: code.len(),
                func: wrap_sw_slow,
                opcode,
            });
        }
        18 => {
            let sub = (opcode >> 21) & 0x1F;
            match sub {
                0 => emit_call_wrap(code, wrap_mfc2, opcode),
                2 => emit_call_wrap(code, wrap_cfc2, opcode),
                4 => emit_call_wrap(code, wrap_mtc2, opcode),
                6 => emit_call_wrap(code, wrap_ctc2, opcode),
                16..=31 => emit_vu_op(code, opcode),
                _ => emit_call_wrap(code, wrap_su_reserved, opcode),
            }
        }
        50 => emit_lwc2(code, opcode, slow_stubs),
        58 => emit_swc2(code, opcode, slow_stubs),
        _ => emit_call_wrap(code, wrap_su_reserved, opcode),
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_lwc2(code: &mut Vec<u8>, opcode: u32, slow_stubs: &mut Vec<SlowMemStub>) {
    let rs = ((opcode >> 21) & 0x1F) as usize;
    let rt = ((opcode >> 16) & 0x1F) as usize;
    let sub = (opcode >> 11) & 0x1F;
    let elem = ((opcode >> 7) & 0xF) as usize;

    match sub {
        0 => {
            // lbv: 100% inline
            emit_dmem_addr_eax(code, rs, voffset_bytes(opcode, 0));
            code.extend_from_slice(&[0x41, 0x0F, 0xB6, 0x8C, 0x04]); // movzx ecx, byte ptr [r12 + rax + RSP_MEM_OFF]
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            let dst_disp = vpr_disp(rt) + (15 - elem) as i32;
            code.extend_from_slice(&[0x41, 0x88, 0x8C, 0x24]); // mov [r12 + dst_disp], cl
            code.extend_from_slice(&dst_disp.to_le_bytes());
        }
        1 if elem.is_multiple_of(2) => {
            // lsv (even element fast path)
            emit_dmem_addr_eax(code, rs, voffset_bytes(opcode, 1));
            code.extend_from_slice(&[0x3D, 0xFE, 0x0F, 0x00, 0x00]); // cmp eax, 0xFFE
            let ja_disp = push_jcc_placeholder(code, 0x87);
            code.extend_from_slice(&[0x41, 0x0F, 0xB7, 0x8C, 0x04]); // movzx ecx, word ptr [r12 + rax + RSP_MEM_OFF]
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            code.extend_from_slice(&[0x66, 0xC1, 0xC1, 0x08]); // rol cx, 8
            let dst_disp = vpr_disp(rt) + ((7 - (elem >> 1)) * 2) as i32;
            code.extend_from_slice(&[0x66, 0x41, 0x89, 0x8C, 0x24]); // mov [r12 + dst_disp], cx
            code.extend_from_slice(&dst_disp.to_le_bytes());
            slow_stubs.push(SlowMemStub {
                jcc_disp_pos: ja_disp,
                resume_pos: code.len(),
                func: wrap_lsv,
                opcode,
            });
        }
        2 if elem.is_multiple_of(4) => {
            // llv (4B-element fast path)
            emit_dmem_addr_eax(code, rs, voffset_bytes(opcode, 2));
            code.extend_from_slice(&[0x3D, 0xFC, 0x0F, 0x00, 0x00]); // cmp eax, 0xFFC
            let ja_disp = push_jcc_placeholder(code, 0x87);
            code.extend_from_slice(&[0x41, 0x8B, 0x8C, 0x04]); // mov ecx, [r12 + rax + RSP_MEM_OFF]
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            code.extend_from_slice(&[0x0F, 0xC9]); // bswap ecx
            let dst_disp = vpr_disp(rt) + ((3 - (elem >> 2)) * 4) as i32;
            code.extend_from_slice(&[0x41, 0x89, 0x8C, 0x24]);
            code.extend_from_slice(&dst_disp.to_le_bytes());
            slow_stubs.push(SlowMemStub {
                jcc_disp_pos: ja_disp,
                resume_pos: code.len(),
                func: wrap_llv,
                opcode,
            });
        }
        3 if elem.is_multiple_of(8) => {
            // ldv (8B-element fast path)
            emit_dmem_addr_eax(code, rs, voffset_bytes(opcode, 3));
            code.extend_from_slice(&[0x3D, 0xF8, 0x0F, 0x00, 0x00]); // cmp eax, 0xFF8
            let ja_disp = push_jcc_placeholder(code, 0x87);
            code.extend_from_slice(&[0x49, 0x8B, 0x8C, 0x04]); // mov rcx, [r12 + rax + RSP_MEM_OFF]
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            code.extend_from_slice(&[0x48, 0x0F, 0xC9]); // bswap rcx
            let dst_disp = vpr_disp(rt) + ((1 - (elem >> 3)) * 8) as i32;
            code.extend_from_slice(&[0x49, 0x89, 0x8C, 0x24]); // mov [r12 + dst_disp], rcx
            code.extend_from_slice(&dst_disp.to_le_bytes());
            slow_stubs.push(SlowMemStub {
                jcc_disp_pos: ja_disp,
                resume_pos: code.len(),
                func: wrap_ldv,
                opcode,
            });
        }
        4 if elem == 0 => {
            // lqv (16B-aligned full vector fast path — 80%+ of RSP vector loads!)
            emit_dmem_addr_eax(code, rs, voffset_bytes(opcode, 4));
            code.extend_from_slice(&[0xA8, 0x0F]); // test al, 15 (checks 16B aligned AND <= 0xFF0!)
            let jnz_disp = push_jcc_placeholder(code, 0x85); // jnz slow_lqv
            // movdqu xmm0, [r12 + rax + RSP_MEM_OFF]
            code.extend_from_slice(&[0xF3, 0x41, 0x0F, 0x6F, 0x84, 0x04]);
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            // movdqu xmm1, [r15 + CTX_BSWAP128_OFF]; pshufb xmm0, xmm1
            code.extend_from_slice(&[0xF3, 0x41, 0x0F, 0x6F, 0x8F]);
            code.extend_from_slice(&CTX_BSWAP128_OFF.to_le_bytes());
            code.extend_from_slice(&[0x66, 0x0F, 0x38, 0x00, 0xC1]);
            xmm_store(code, 0, vpr_disp(rt));
            slow_stubs.push(SlowMemStub {
                jcc_disp_pos: jnz_disp,
                resume_pos: code.len(),
                func: wrap_lqv,
                opcode,
            });
        }
        1 => emit_call_wrap(code, wrap_lsv, opcode),
        2 => emit_call_wrap(code, wrap_llv, opcode),
        3 => emit_call_wrap(code, wrap_ldv, opcode),
        4 => emit_call_wrap(code, wrap_lqv, opcode),
        5 => emit_call_wrap(code, wrap_lrv, opcode),
        6 => emit_call_wrap(code, wrap_lpv, opcode),
        7 => emit_call_wrap(code, wrap_luv, opcode),
        8 => emit_call_wrap(code, wrap_lhv, opcode),
        9 => emit_call_wrap(code, wrap_lfv, opcode),
        10 => {} // lwv is a no-op (`rsp_su_instructions::lwv`)
        11 => emit_call_wrap(code, wrap_ltv, opcode),
        _ => emit_call_wrap(code, wrap_su_reserved, opcode),
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_swc2(code: &mut Vec<u8>, opcode: u32, slow_stubs: &mut Vec<SlowMemStub>) {
    let rs = ((opcode >> 21) & 0x1F) as usize;
    let rt = ((opcode >> 16) & 0x1F) as usize;
    let sub = (opcode >> 11) & 0x1F;
    let elem = ((opcode >> 7) & 0xF) as usize;

    match sub {
        0 => {
            // sbv: 100% inline
            emit_dmem_addr_eax(code, rs, voffset_bytes(opcode, 0));
            let src_disp = vpr_disp(rt) + (15 - elem) as i32;
            code.extend_from_slice(&[0x41, 0x0F, 0xB6, 0x8C, 0x24]); // movzx ecx, byte ptr [r12 + src_disp]
            code.extend_from_slice(&src_disp.to_le_bytes());
            code.extend_from_slice(&[0x41, 0x88, 0x8C, 0x04]); // mov [r12 + rax + RSP_MEM_OFF], cl
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
        }
        1 if elem.is_multiple_of(2) => {
            // ssv (even element fast path)
            emit_dmem_addr_eax(code, rs, voffset_bytes(opcode, 1));
            code.extend_from_slice(&[0x3D, 0xFE, 0x0F, 0x00, 0x00]);
            let ja_disp = push_jcc_placeholder(code, 0x87);
            let src_disp = vpr_disp(rt) + ((7 - (elem >> 1)) * 2) as i32;
            code.extend_from_slice(&[0x41, 0x0F, 0xB7, 0x8C, 0x24]);
            code.extend_from_slice(&src_disp.to_le_bytes());
            code.extend_from_slice(&[0x66, 0xC1, 0xC1, 0x08]); // rol cx, 8
            code.extend_from_slice(&[0x66, 0x41, 0x89, 0x8C, 0x04]);
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            slow_stubs.push(SlowMemStub {
                jcc_disp_pos: ja_disp,
                resume_pos: code.len(),
                func: wrap_ssv,
                opcode,
            });
        }
        2 if elem.is_multiple_of(4) => {
            // slv (4B-element fast path)
            emit_dmem_addr_eax(code, rs, voffset_bytes(opcode, 2));
            code.extend_from_slice(&[0x3D, 0xFC, 0x0F, 0x00, 0x00]);
            let ja_disp = push_jcc_placeholder(code, 0x87);
            let src_disp = vpr_disp(rt) + ((3 - (elem >> 2)) * 4) as i32;
            code.extend_from_slice(&[0x41, 0x8B, 0x8C, 0x24]);
            code.extend_from_slice(&src_disp.to_le_bytes());
            code.extend_from_slice(&[0x0F, 0xC9]); // bswap ecx
            code.extend_from_slice(&[0x41, 0x89, 0x8C, 0x04]);
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            slow_stubs.push(SlowMemStub {
                jcc_disp_pos: ja_disp,
                resume_pos: code.len(),
                func: wrap_slv,
                opcode,
            });
        }
        3 if elem.is_multiple_of(8) => {
            // sdv (8B-element fast path)
            emit_dmem_addr_eax(code, rs, voffset_bytes(opcode, 3));
            code.extend_from_slice(&[0x3D, 0xF8, 0x0F, 0x00, 0x00]);
            let ja_disp = push_jcc_placeholder(code, 0x87);
            let src_disp = vpr_disp(rt) + ((1 - (elem >> 3)) * 8) as i32;
            code.extend_from_slice(&[0x49, 0x8B, 0x8C, 0x24]);
            code.extend_from_slice(&src_disp.to_le_bytes());
            code.extend_from_slice(&[0x48, 0x0F, 0xC9]); // bswap rcx
            code.extend_from_slice(&[0x49, 0x89, 0x8C, 0x04]);
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            slow_stubs.push(SlowMemStub {
                jcc_disp_pos: ja_disp,
                resume_pos: code.len(),
                func: wrap_sdv,
                opcode,
            });
        }
        4 if elem == 0 => {
            // sqv (16B-aligned full vector fast path!)
            emit_dmem_addr_eax(code, rs, voffset_bytes(opcode, 4));
            code.extend_from_slice(&[0xA8, 0x0F]); // test al, 15
            let jnz_disp = push_jcc_placeholder(code, 0x85);
            xmm_load(code, 0, vpr_disp(rt));
            code.extend_from_slice(&[0xF3, 0x41, 0x0F, 0x6F, 0x8F]); // movdqu xmm1, [r15 + CTX_BSWAP128_OFF]
            code.extend_from_slice(&CTX_BSWAP128_OFF.to_le_bytes());
            code.extend_from_slice(&[0x66, 0x0F, 0x38, 0x00, 0xC1]); // pshufb xmm0, xmm1
            code.extend_from_slice(&[0xF3, 0x41, 0x0F, 0x7F, 0x84, 0x04]); // movdqu [r12 + rax + RSP_MEM_OFF], xmm0
            code.extend_from_slice(&RSP_MEM_OFF.to_le_bytes());
            slow_stubs.push(SlowMemStub {
                jcc_disp_pos: jnz_disp,
                resume_pos: code.len(),
                func: wrap_sqv,
                opcode,
            });
        }
        1 => emit_call_wrap(code, wrap_ssv, opcode),
        2 => emit_call_wrap(code, wrap_slv, opcode),
        3 => emit_call_wrap(code, wrap_sdv, opcode),
        4 => emit_call_wrap(code, wrap_sqv, opcode),
        5 => emit_call_wrap(code, wrap_srv, opcode),
        6 => emit_call_wrap(code, wrap_spv, opcode),
        7 => emit_call_wrap(code, wrap_suv, opcode),
        8 => emit_call_wrap(code, wrap_shv, opcode),
        9 => emit_call_wrap(code, wrap_sfv, opcode),
        10 => emit_call_wrap(code, wrap_swv, opcode),
        11 => emit_call_wrap(code, wrap_stv, opcode),
        _ => emit_call_wrap(code, wrap_su_reserved, opcode),
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_vu_op(code: &mut Vec<u8>, opcode: u32) {
    let ve = ((opcode >> 21) & 0xF) as usize;
    let vt = ((opcode >> 16) & 0x1F) as usize;
    let vs = ((opcode >> 11) & 0x1F) as usize;
    let vd = ((opcode >> 6) & 0x1F) as usize;
    let func = opcode & 0x3F;

    match func {
        55 | 63 => {} // vnop
        29 => {
            // vsar
            match ve {
                8 => xmm_load(code, 0, RSP_ACCH_OFF),
                9 => xmm_load(code, 0, RSP_ACCM_OFF),
                10 => xmm_load(code, 0, RSP_ACCL_OFF),
                _ => xmm_zero(code, 0),
            }
            xmm_store(code, 0, vpr_disp(vd));
        }
        40..=45 => {
            // vand(40), vnand(41), vor(42), vnor(43), vxor(44), vnxor(45)
            xmm_load(code, 0, vpr_disp(vs));
            emit_load_vte(code, 1, 2, vt, ve);
            match func {
                40 | 41 => xmm_op(code, 0xDB, 0, 1), // pand
                42 | 43 => xmm_op(code, 0xEB, 0, 1), // por
                _ => xmm_op(code, 0xEF, 0, 1),       // pxor
            }
            if matches!(func, 41 | 43 | 45) {
                xmm_ones(code, 2);
                xmm_op(code, 0xEF, 0, 2);
            }
            xmm_store(code, 0, RSP_ACCL_OFF);
            xmm_store(code, 0, vpr_disp(vd));
        }
        4 => {
            // vmudl
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_op(code, 0xE4, 1, 2); // pmulhuw xmm1, xmm2
            xmm_zero(code, 0);
            xmm_store(code, 1, RSP_ACCL_OFF);
            xmm_store(code, 0, RSP_ACCM_OFF);
            xmm_store(code, 0, RSP_ACCH_OFF);
            xmm_store(code, 1, vpr_disp(vd));
        }
        5 | 6 => {
            // vmudm(5) / vmudn(6)
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_mov(code, 3, 1);
            xmm_op(code, 0xD5, 3, 2); // pmullw xmm3, xmm2 (accl)
            xmm_store(code, 3, RSP_ACCL_OFF);
            xmm_mov(code, 4, 1);
            xmm_op(code, 0xE4, 4, 2); // pmulhuw xmm4, xmm2
            if func == 5 {
                xmm_sraw(code, 1, 15);
                xmm_op(code, 0xDB, 1, 2); // pand xmm1, xmm2
                xmm_op(code, 0xF9, 4, 1); // psubw xmm4, xmm1
            } else {
                xmm_sraw(code, 2, 15);
                xmm_op(code, 0xDB, 2, 1); // pand xmm2, xmm1
                xmm_op(code, 0xF9, 4, 2); // psubw xmm4, xmm2
            }
            xmm_mov(code, 5, 4);
            xmm_sraw(code, 5, 15);
            xmm_store(code, 4, RSP_ACCM_OFF);
            xmm_store(code, 5, RSP_ACCH_OFF);
            xmm_store(code, if func == 5 { 4 } else { 3 }, vpr_disp(vd));
        }
        7 => {
            // vmudh
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_zero(code, 0);
            xmm_store(code, 0, RSP_ACCL_OFF);
            xmm_mov(code, 3, 1);
            xmm_op(code, 0xD5, 3, 2); // pmullw -> accm
            xmm_op(code, 0xE5, 1, 2); // pmulhw -> acch
            xmm_store(code, 3, RSP_ACCM_OFF);
            xmm_store(code, 1, RSP_ACCH_OFF);
            xmm_mov(code, 4, 3);
            xmm_op(code, 0x61, 4, 1); // punpcklwd
            xmm_op(code, 0x69, 3, 1); // punpckhwd
            xmm_op(code, 0x6B, 4, 3); // packssdw
            xmm_store(code, 4, vpr_disp(vd));
        }
        0 | 1 => {
            // vmulf(0) / vmulu(1)
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_mov(code, 3, 1);
            xmm_op(code, 0xD5, 3, 2); // lo = pmullw
            xmm_mov(code, 4, 1);
            xmm_op(code, 0xE5, 4, 2); // hi = pmulhw
            xmm_mov(code, 5, 3);
            xmm_srlw(code, 5, 15); // sign1
            xmm_op(code, 0xFD, 3, 3); // lo_doubled = paddw(lo, lo)
            xmm_mov(code, 0, 3);
            xmm_srlw(code, 0, 15); // sign2
            xmm_op(code, 0xFD, 5, 0); // sign1 + sign2
            xmm_ones(code, 0);
            xmm_sllw(code, 0, 15); // -32768
            xmm_op(code, 0xFD, 0, 3); // accl = -32768 + lo_doubled
            xmm_store(code, 0, RSP_ACCL_OFF);
            xmm_sllw(code, 4, 1);
            xmm_op(code, 0xFD, 4, 5); // accm
            xmm_store(code, 4, RSP_ACCM_OFF);
            xmm_mov(code, 5, 4);
            xmm_sraw(code, 5, 15); // neg
            xmm_op(code, 0x75, 1, 2); // neq = pcmpeqw(vs, vte)
            if func == 0 {
                xmm_mov(code, 0, 1);
                xmm_op(code, 0xDB, 0, 5); // eq = neq & neg
                xmm_op(code, 0xDF, 1, 5); // acch = (!neq) & neg
                xmm_store(code, 1, RSP_ACCH_OFF);
                xmm_op(code, 0xFD, 4, 0); // accm + eq
                xmm_store(code, 4, vpr_disp(vd));
            } else {
                xmm_op(code, 0xDF, 1, 5); // acch = (!neq) & neg
                xmm_store(code, 1, RSP_ACCH_OFF);
                xmm_op(code, 0xEB, 4, 5); // result = accm | neg
                xmm_op(code, 0xDF, 1, 4); // (!acch) & result
                xmm_store(code, 1, vpr_disp(vd));
            }
        }
        8 => {
            // vmacf
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_mov(code, 3, 1);
            xmm_op(code, 0xD5, 3, 2); // lo
            xmm_op(code, 0xE5, 1, 2); // hi
            xmm_mov(code, 4, 3);
            xmm_srlw(code, 4, 15); // carry
            xmm_mov(code, 5, 1);
            xmm_sllw(code, 5, 1);
            xmm_op(code, 0xEB, 5, 4); // md
            xmm_sllw(code, 3, 1); // lo_doubled
            xmm_sraw(code, 1, 15); // hi_sign

            xmm_load(code, 2, RSP_ACCL_OFF);
            xmm_mov(code, 4, 2);
            xmm_op(code, 0xFD, 4, 3); // accl
            xmm_store(code, 4, RSP_ACCL_OFF);
            xmm_op(code, 0xDD, 2, 3); // paddusw
            xmm_op(code, 0x75, 2, 4);
            xmm_zero(code, 0);
            xmm_op(code, 0x75, 2, 0); // borrow_from_l

            xmm_op(code, 0xF9, 5, 2); // md_adjusted = md - borrow_from_l
            xmm_mov(code, 3, 5);
            xmm_op(code, 0x75, 3, 0); // zero_md
            xmm_op(code, 0xDB, 3, 2); // borrow_to_h
            xmm_op(code, 0xF9, 1, 3); // hi_adjusted

            xmm_load(code, 2, RSP_ACCM_OFF);
            xmm_mov(code, 4, 2);
            xmm_op(code, 0xFD, 4, 5); // accm
            xmm_store(code, 4, RSP_ACCM_OFF);
            xmm_op(code, 0xDD, 2, 5);
            xmm_op(code, 0x75, 2, 4);
            xmm_op(code, 0x75, 2, 0); // borrow_from_m

            xmm_load(code, 3, RSP_ACCH_OFF);
            xmm_op(code, 0xFD, 3, 1);
            xmm_op(code, 0xF9, 3, 2); // acch
            xmm_store(code, 3, RSP_ACCH_OFF);

            xmm_mov(code, 1, 4);
            xmm_op(code, 0x61, 1, 3);
            xmm_op(code, 0x69, 4, 3);
            xmm_op(code, 0x6B, 1, 4);
            xmm_store(code, 1, vpr_disp(vd));
        }
        12 => {
            // vmadl
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_op(code, 0xE4, 1, 2); // hi = pmulhuw
            xmm_load(code, 3, RSP_ACCL_OFF);
            xmm_mov(code, 4, 3);
            xmm_op(code, 0xFD, 4, 1); // accl
            xmm_store(code, 4, RSP_ACCL_OFF);
            xmm_op(code, 0xDD, 3, 1);
            xmm_op(code, 0x75, 3, 4);
            xmm_zero(code, 0);
            xmm_op(code, 0x75, 3, 0); // borrow

            xmm_load(code, 1, RSP_ACCM_OFF);
            xmm_mov(code, 5, 1);
            xmm_op(code, 0xF9, 5, 3); // accm = accm_old - borrow
            xmm_store(code, 5, RSP_ACCM_OFF);
            xmm_mov(code, 2, 0);
            xmm_op(code, 0xF9, 2, 3); // 0 - borrow
            xmm_op(code, 0xDD, 1, 2);
            xmm_op(code, 0x75, 1, 5);
            xmm_op(code, 0x75, 1, 0); // borrow_h

            xmm_load(code, 3, RSP_ACCH_OFF);
            xmm_op(code, 0xF9, 3, 1); // acch
            xmm_store(code, 3, RSP_ACCH_OFF);

            xmm_mov(code, 2, 3);
            xmm_sraw(code, 2, 15); // nhi
            xmm_sraw(code, 5, 15); // nmd
            xmm_op(code, 0x75, 3, 2); // shi
            xmm_op(code, 0x75, 5, 2); // smd
            xmm_mov(code, 0, 5);
            xmm_op(code, 0xDB, 0, 3); // cmask in xmm0
            xmm_zero(code, 1);
            xmm_op(code, 0x75, 2, 1); // cval
            xmm_pblendvb(code, 2, 4); // blendv(cval=xmm2, accl=xmm4, cmask=xmm0)
            xmm_store(code, 2, vpr_disp(vd));
        }
        13 | 14 => {
            // vmadm(13) / vmadn(14)
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_mov(code, 3, 1);
            xmm_op(code, 0xD5, 3, 2); // lo
            xmm_mov(code, 4, 1);
            xmm_op(code, 0xE4, 4, 2); // hi = pmulhuw
            if func == 13 {
                xmm_sraw(code, 1, 15);
                xmm_op(code, 0xDB, 1, 2);
                xmm_op(code, 0xF9, 4, 1);
            } else {
                xmm_sraw(code, 2, 15);
                xmm_op(code, 0xDB, 2, 1);
                xmm_op(code, 0xF9, 4, 2);
            }

            xmm_load(code, 1, RSP_ACCL_OFF);
            xmm_mov(code, 2, 1);
            xmm_op(code, 0xFD, 2, 3); // accl
            xmm_store(code, 2, RSP_ACCL_OFF);
            xmm_op(code, 0xDD, 1, 3);
            xmm_op(code, 0x75, 1, 2);
            xmm_zero(code, 0);
            xmm_op(code, 0x75, 1, 0); // borrow
            xmm_op(code, 0xF9, 4, 1); // hi -= borrow

            xmm_load(code, 1, RSP_ACCM_OFF);
            xmm_mov(code, 5, 1);
            xmm_op(code, 0xFD, 5, 4); // accm
            xmm_store(code, 5, RSP_ACCM_OFF);
            xmm_op(code, 0xDD, 1, 4);
            xmm_op(code, 0x75, 1, 5);
            xmm_op(code, 0x75, 1, 0); // borrow_h

            xmm_sraw(code, 4, 15); // hi_sign
            xmm_load(code, 3, RSP_ACCH_OFF);
            xmm_op(code, 0xFD, 3, 4);
            xmm_op(code, 0xF9, 3, 1); // acch
            xmm_store(code, 3, RSP_ACCH_OFF);

            if func == 13 {
                xmm_mov(code, 4, 5);
                xmm_op(code, 0x61, 4, 3);
                xmm_op(code, 0x69, 5, 3);
                xmm_op(code, 0x6B, 4, 5);
                xmm_store(code, 4, vpr_disp(vd));
            } else {
                xmm_mov(code, 4, 3);
                xmm_sraw(code, 4, 15); // nhi
                xmm_sraw(code, 5, 15); // nmd
                xmm_op(code, 0x75, 3, 4); // shi
                xmm_op(code, 0x75, 5, 4); // smd
                xmm_mov(code, 0, 5);
                xmm_op(code, 0xDB, 0, 3); // cmask in xmm0
                xmm_zero(code, 1);
                xmm_op(code, 0x75, 4, 1); // cval
                xmm_pblendvb(code, 4, 2); // blendv(cval=xmm4, accl=xmm2, cmask=xmm0)
                xmm_store(code, 4, vpr_disp(vd));
            }
        }
        15 => {
            // vmadh
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_mov(code, 3, 1);
            xmm_op(code, 0xD5, 3, 2); // lo
            xmm_op(code, 0xE5, 1, 2); // hi = pmulhw
            xmm_load(code, 4, RSP_ACCM_OFF);
            xmm_mov(code, 5, 4);
            xmm_op(code, 0xFD, 5, 3); // accm
            xmm_store(code, 5, RSP_ACCM_OFF);
            xmm_op(code, 0xDD, 4, 3);
            xmm_op(code, 0x75, 4, 5);
            xmm_zero(code, 0);
            xmm_op(code, 0x75, 4, 0); // borrow
            xmm_op(code, 0xF9, 1, 4); // hi -= borrow
            xmm_load(code, 2, RSP_ACCH_OFF);
            xmm_op(code, 0xFD, 2, 1); // acch
            xmm_store(code, 2, RSP_ACCH_OFF);
            xmm_mov(code, 4, 5);
            xmm_op(code, 0x61, 4, 2);
            xmm_op(code, 0x69, 5, 2);
            xmm_op(code, 0x6B, 4, 5);
            xmm_store(code, 4, vpr_disp(vd));
        }
        16 => {
            // vadd
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_load(code, 3, RSP_VCOL_OFF);
            xmm_mov(code, 4, 1);
            xmm_op(code, 0xFD, 4, 2);
            xmm_op(code, 0xF9, 4, 3);
            xmm_store(code, 4, RSP_ACCL_OFF);
            xmm_mov(code, 4, 1);
            xmm_op(code, 0xEA, 4, 2); // pminsw
            xmm_op(code, 0xEE, 1, 2); // pmaxsw
            xmm_op(code, 0xE9, 4, 3); // psubsw
            xmm_op(code, 0xED, 4, 1); // paddsw
            xmm_store(code, 4, vpr_disp(vd));
            xmm_zero(code, 0);
            xmm_store(code, 0, RSP_VCOL_OFF);
            xmm_store(code, 0, RSP_VCOH_OFF);
        }
        17 => {
            // vsub
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_load(code, 3, RSP_VCOL_OFF);
            xmm_mov(code, 4, 2);
            xmm_op(code, 0xF9, 4, 3); // udiff
            xmm_op(code, 0xE9, 2, 3); // sdiff
            xmm_mov(code, 5, 1);
            xmm_op(code, 0xF9, 5, 4);
            xmm_store(code, 5, RSP_ACCL_OFF);
            xmm_mov(code, 5, 2);
            xmm_op(code, 0x65, 5, 4); // pcmpgtw(sdiff, udiff)
            xmm_op(code, 0xE9, 1, 2); // psubsw(vs, sdiff)
            xmm_op(code, 0xED, 1, 5); // paddsw
            xmm_store(code, 1, vpr_disp(vd));
            xmm_zero(code, 0);
            xmm_store(code, 0, RSP_VCOL_OFF);
            xmm_store(code, 0, RSP_VCOH_OFF);
        }
        19 => {
            // vabs
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_zero(code, 0);
            xmm_mov(code, 3, 1);
            xmm_op(code, 0x75, 3, 0); // vs0
            xmm_sraw(code, 1, 15); // slt
            xmm_op(code, 0xDF, 3, 2); // (!vs0) & vte
            xmm_op(code, 0xEF, 3, 1); // ^ slt
            xmm_mov(code, 4, 3);
            xmm_op(code, 0xF9, 4, 1);
            xmm_store(code, 4, RSP_ACCL_OFF);
            xmm_op(code, 0xE9, 3, 1);
            xmm_store(code, 3, vpr_disp(vd));
        }
        20 => {
            // vaddc
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_mov(code, 3, 1);
            xmm_op(code, 0xDD, 3, 2); // paddusw
            xmm_op(code, 0xFD, 1, 2); // paddw -> accl
            xmm_store(code, 1, RSP_ACCL_OFF);
            xmm_store(code, 1, vpr_disp(vd));
            xmm_op(code, 0x75, 3, 1);
            xmm_zero(code, 0);
            xmm_op(code, 0x75, 3, 0);
            xmm_store(code, 3, RSP_VCOL_OFF);
            xmm_store(code, 0, RSP_VCOH_OFF);
        }
        21 => {
            // vsubc
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_mov(code, 3, 1);
            xmm_op(code, 0xD9, 3, 2); // psubusw
            xmm_mov(code, 4, 1);
            xmm_op(code, 0x75, 4, 2); // equal
            xmm_zero(code, 0);
            xmm_op(code, 0x75, 3, 0); // diff0
            xmm_mov(code, 5, 4);
            xmm_op(code, 0x75, 5, 0);
            xmm_store(code, 5, RSP_VCOH_OFF);
            xmm_op(code, 0xDF, 4, 3); // (!equal) & diff0
            xmm_store(code, 4, RSP_VCOL_OFF);
            xmm_op(code, 0xF9, 1, 2);
            xmm_store(code, 1, RSP_ACCL_OFF);
            xmm_store(code, 1, vpr_disp(vd));
        }
        39 => {
            // vmrg
            xmm_load(code, 1, vpr_disp(vs));
            emit_load_vte(code, 2, 3, vt, ve);
            xmm_load(code, 0, RSP_VCCL_OFF);
            xmm_pblendvb(code, 2, 1); // blendv(vte=xmm2, vs=xmm1, vccl=xmm0)
            xmm_store(code, 2, RSP_ACCL_OFF);
            xmm_store(code, 2, vpr_disp(vd));
            xmm_zero(code, 0);
            xmm_store(code, 0, RSP_VCOH_OFF);
            xmm_store(code, 0, RSP_VCOL_OFF);
        }
        2 => emit_call_wrap(code, wrap_vrndp, opcode),
        3 => emit_call_wrap(code, wrap_vmulq, opcode),
        9 => emit_call_wrap(code, wrap_vmacu, opcode),
        10 => emit_call_wrap(code, wrap_vrndn, opcode),
        11 => emit_call_wrap(code, wrap_vmacq, opcode),
        32 => emit_call_wrap(code, wrap_vlt, opcode),
        33 => emit_call_wrap(code, wrap_veq, opcode),
        34 => emit_call_wrap(code, wrap_vne, opcode),
        35 => emit_call_wrap(code, wrap_vge, opcode),
        36 => emit_call_wrap(code, wrap_vcl, opcode),
        37 => emit_call_wrap(code, wrap_vch, opcode),
        38 => emit_call_wrap(code, wrap_vcr, opcode),
        48 => emit_call_wrap(code, wrap_vrcp, opcode),
        49 => emit_call_wrap(code, wrap_vrcpl, opcode),
        50 => emit_call_wrap(code, wrap_vrcph, opcode),
        51 => emit_call_wrap(code, wrap_vmov, opcode),
        52 => emit_call_wrap(code, wrap_vrsq, opcode),
        53 => emit_call_wrap(code, wrap_vrsql, opcode),
        54 => emit_call_wrap(code, wrap_vrsqh, opcode),
        _ => {
            // vzero (18, 22..28, 30..31, 46..47, 56..62)
            xmm_load(code, 0, vpr_disp(vs));
            emit_load_vte(code, 1, 2, vt, ve);
            xmm_op(code, 0xFD, 0, 1);
            xmm_store(code, 0, RSP_ACCL_OFF);
            xmm_zero(code, 0);
            xmm_store(code, 0, vpr_disp(vd));
        }
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_dmem_addr_eax(code: &mut Vec<u8>, rs: usize, imm_se32: i32) {
    if rs == 0 {
        code.push(0xB8);
        code.extend_from_slice(&((imm_se32 as u32) & 0xFFF).to_le_bytes());
    } else {
        emit_load_gpr32_eax(code, rs);
        if imm_se32 != 0 {
            code.push(0x05);
            code.extend_from_slice(&(imm_se32 as u32).to_le_bytes());
        }
        code.extend_from_slice(&[0x25, 0xFF, 0x0F, 0x00, 0x00]);
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn push_jcc_placeholder(code: &mut Vec<u8>, cond_byte: u8) -> usize {
    code.extend_from_slice(&[0x0F, cond_byte, 0, 0, 0, 0]);
    code.len() - 4
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn patch_rel32_vec(code: &mut [u8], disp_pos: usize, target_pos: usize) {
    let rel = (target_pos as isize) - ((disp_pos + 4) as isize);
    let rel32 = i32::try_from(rel).expect("RSP block local branch out of i32 range");
    code[disp_pos..disp_pos + 4].copy_from_slice(&rel32.to_le_bytes());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
struct SlowMemStub {
    jcc_disp_pos: usize,
    resume_pos: usize,
    func: unsafe extern "system" fn(*mut device::Device, u32),
    opcode: u32,
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_dual_issue_update(code: &mut Vec<u8>, op_is_vu: &[bool], extra_cycles: u32) {
    if op_is_vu.is_empty() {
        if extra_cycles != 0 {
            code.extend_from_slice(&[0x49, 0x81, 0xC5]);
            code.extend_from_slice(&extra_cycles.to_le_bytes());
        }
        return;
    }

    let mut cyc = [0u8; 4];
    let mut ns = [0u8; 4];
    for s in 0..4u8 {
        let mut last_vu = (s & 1) != 0;
        let mut pipe_full = (s & 2) != 0;
        let mut c = extra_cycles;
        for &is_vu in op_is_vu {
            if is_vu == last_vu {
                c += 1;
                pipe_full = false;
            } else {
                last_vu = is_vu;
                if pipe_full {
                    c += 1;
                    pipe_full = false;
                } else {
                    pipe_full = true;
                }
            }
        }
        cyc[s as usize] = u8::try_from(c).expect("RSP block cycle delta fits in u8");
        ns[s as usize] = u8::from(last_vu) | (u8::from(pipe_full) << 1);
    }

    if cyc[0] == cyc[1] && cyc[1] == cyc[2] && cyc[2] == cyc[3] {
        if cyc[0] != 0 {
            code.extend_from_slice(&[0x49, 0x83, 0xC5, cyc[0]]);
        }
    } else {
        let packed_cyc = u32::from(cyc[0])
            | (u32::from(cyc[1]) << 8)
            | (u32::from(cyc[2]) << 16)
            | (u32::from(cyc[3]) << 24);
        code.extend_from_slice(&[0x44, 0x89, 0xF1, 0xC1, 0xE1, 0x03, 0xB8]);
        code.extend_from_slice(&packed_cyc.to_le_bytes());
        code.extend_from_slice(&[0xD3, 0xE8, 0x0F, 0xB6, 0xC0, 0x49, 0x01, 0xC5]);
    }

    if ns[0] == ns[1] && ns[1] == ns[2] && ns[2] == ns[3] {
        code.extend_from_slice(&[0x41, 0xBE]);
        code.extend_from_slice(&u32::from(ns[0]).to_le_bytes());
    } else {
        let packed_ns = u32::from(ns[0])
            | (u32::from(ns[1]) << 8)
            | (u32::from(ns[2]) << 16)
            | (u32::from(ns[3]) << 24);
        code.extend_from_slice(&[0x44, 0x89, 0xF1, 0xC1, 0xE1, 0x03, 0xB8]);
        code.extend_from_slice(&packed_ns.to_le_bytes());
        code.extend_from_slice(&[0xD3, 0xE8, 0x83, 0xE0, 0x03, 0x41, 0x89, 0xC6]);
    }
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_static_transition(code: &mut Vec<u8>, target_idx: usize) {
    let idx = target_idx & 0x3FF;
    let sp_pc = (idx * 4) as u32;
    code.extend_from_slice(&[0x41, 0xC7, 0x84, 0x24]);
    code.extend_from_slice(&SP_PC_OFF.to_le_bytes());
    code.extend_from_slice(&sp_pc.to_le_bytes());

    code.extend_from_slice(&[0xFF, 0xCB]); // dec ebx
    let jz_pos = push_jcc_placeholder(code, 0x84);

    // Constant-offset jump through L1D-hot `ctx.table[idx]` (`[r15 + idx*8]`) while setting `eax = idx`
    // in case `ctx.table[idx]` still points to `compile_stub_rx`!
    code.push(0xB8);
    code.extend_from_slice(&(idx as u32).to_le_bytes());
    code.extend_from_slice(&[0x41, 0xFF, 0xA7]); // jmp qword ptr [r15 + idx*8]
    code.extend_from_slice(&((idx * 8) as i32).to_le_bytes());

    let budget_exit_pos = code.len();
    patch_rel32_vec(code, jz_pos, budget_exit_pos);
    code.extend_from_slice(&[0x41, 0xFF, 0xA7]);
    code.extend_from_slice(&CTX_EXIT_RX_OFF.to_le_bytes());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_dynamic_transition_from_stack32(code: &mut Vec<u8>, check_sync: bool) {
    code.extend_from_slice(&[0x8B, 0x44, 0x24, 0x20]); // mov eax, [rsp + 32]
    code.extend_from_slice(&[0x8D, 0x0C, 0x85, 0x00, 0x00, 0x00, 0x00]); // lea ecx, [rax*4]
    code.extend_from_slice(&[0x41, 0x89, 0x8C, 0x24]); // mov [r12 + SP_PC_OFF], ecx
    code.extend_from_slice(&SP_PC_OFF.to_le_bytes());

    // Commit the saved destination even on sync: a delay-slot MFC0 cannot be replayed.
    let sync_exit = check_sync.then(|| {
        code.extend_from_slice(&[0x41, 0x80, 0xBC, 0x24]);
        code.extend_from_slice(&RSP_SYNC_OFF.to_le_bytes());
        code.push(0);
        push_jcc_placeholder(code, 0x85)
    });
    code.extend_from_slice(&[0xFF, 0xCB]); // dec ebx
    let jz_pos = push_jcc_placeholder(code, 0x84);
    code.extend_from_slice(&[0x41, 0xFF, 0x24, 0xC7]); // jmp qword ptr [r15 + rax*8]

    let budget_exit_pos = code.len();
    if let Some(patch) = sync_exit {
        patch_rel32_vec(code, patch, budget_exit_pos);
    }
    patch_rel32_vec(code, jz_pos, budget_exit_pos);
    code.extend_from_slice(&[0x41, 0xFF, 0xA7]);
    code.extend_from_slice(&CTX_EXIT_RX_OFF.to_le_bytes());
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
unsafe extern "system" fn end_poll(device: *mut device::Device, pc: u32) {
    let dev = unsafe { &mut *device };
    dev.rsp.cpu.branch_state.state = device::cpu::State::DelaySlotTaken;
    dev.rsp.cpu.branch_state.pc = pc.wrapping_sub(4);
    dev.rsp.cpu.sync_point = true;
    dev.rsp.regs2[device::rsp_interface::SP_PC_REG] = (pc + 4) & 0xffc;
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_cop0_transfer(code: &mut Vec<u8>, ops: &[bool], opcode: u32, sp_pc: u32) {
    let func: unsafe extern "system" fn(*mut device::Device, u32) = match (opcode >> 21) & 31 {
        0 => wrap_mfc0,
        4 => wrap_mtc0,
        _ => wrap_su_reserved,
    };
    code.extend_from_slice(&[0x41, 0xC7, 0x84, 0x24]);
    code.extend_from_slice(&SP_PC_OFF.to_le_bytes());
    code.extend_from_slice(&sp_pc.to_le_bytes());
    // Upstream DMA/DPC timing reads the mid-burst cycle_counter (elapsed_cpu_cycles):
    // account the earlier ops and spill r13 before the helper, then reload its result
    // (mfc0 adds its own 2 cycles).
    emit_dual_issue_update(code, ops, 0);
    code.extend_from_slice(&[0x4D, 0x89, 0xAC, 0x24]); // mov [r12 + cycle_counter], r13
    code.extend_from_slice(&RSP_CYCLE_OFF.to_le_bytes());
    emit_call_wrap(code, func, opcode);
    code.extend_from_slice(&[0x4D, 0x8B, 0xAC, 0x24]); // mov r13, [r12 + cycle_counter]
    code.extend_from_slice(&RSP_CYCLE_OFF.to_le_bytes());
    emit_dual_issue_update(code, &[false], 0);
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_dynamic_delay(
    code: &mut Vec<u8>, ops: &[bool], delay: u32, delay_idx: usize, stubs: &mut Vec<SlowMemStub>,
) {
    if delay >> 26 != 16 {
        emit_straight_line_op(code, delay, stubs);
        emit_dual_issue_update(code, ops, 0);
    } else {
        // DMA and DPC writes observe cycles through the branch, before the delay slot.
        emit_cop0_transfer(code, &ops[..ops.len() - 1], delay, (delay_idx * 4) as u32);
    }
    emit_dynamic_transition_from_stack32(code, delay >> 26 == 16);
}

/// Emits an RSP basic block starting at `start_idx` and returns `span_len` (the exact number of
/// consecutive IMEM words from `start_idx` inspected/consumed by this block, `1..=65`).
#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_rsp_block(
    code: &mut Vec<u8>,
    instrs: &[device::rsp_cpu::Instructions; IMEM_WORDS],
    start_idx: usize,
) -> usize {
    let mut op_is_vu: Vec<bool> = Vec::with_capacity(MAX_RSP_BLOCK_INSNS);
    let mut slow_stubs: Vec<SlowMemStub> = Vec::new();
    let mut idx = start_idx & 0x3FF;

    while op_is_vu.len() < MAX_RSP_BLOCK_INSNS {
        let opcode = instrs[idx].opcode;
        let sp_pc = (idx * 4) as u32;
        let primary = opcode >> 26;

        // 1. `break_` (SPECIAL 13)
        if primary == 0 && (opcode & 0x3F) == 13 {
            emit_dual_issue_update(code, &op_is_vu, 0);
            code.extend_from_slice(&[0x41, 0xC6, 0x84, 0x24]);
            code.extend_from_slice(&RSP_BROKEN_OFF.to_le_bytes());
            code.push(1);
            code.extend_from_slice(&[0x41, 0xC7, 0x84, 0x24]);
            code.extend_from_slice(&SP_PC_OFF.to_le_bytes());
            code.extend_from_slice(&sp_pc.wrapping_add(4).to_le_bytes());
            code.extend_from_slice(&[0x41, 0xFF, 0xA7]);
            code.extend_from_slice(&CTX_EXIT_RX_OFF.to_le_bytes());
            emit_slow_mem_stubs(code, &slow_stubs);
            return op_is_vu.len() + 1;
        }

        // 2. COP0 (`mfc0` / `mtc0`)
        if primary == 16 {
            emit_cop0_transfer(code, &op_is_vu, opcode, sp_pc);
            op_is_vu.push(false);

            let next_idx = (idx + 1) & 0x3FF;
            // pc += 4 after the helper (not a fixed next_pc): a sync-ending mfc0 rewinds SP_PC
            // by 4 so it re-executes on resume (rsp_su_instructions::mfc0).
            code.extend_from_slice(&[0x41, 0x83, 0x84, 0x24]); // add dword [r12 + sp_pc], 4
            code.extend_from_slice(&SP_PC_OFF.to_le_bytes());
            code.push(4);
            code.extend_from_slice(&[0x41, 0x81, 0xA4, 0x24]); // and dword [r12 + sp_pc], 0xFFC
            code.extend_from_slice(&SP_PC_OFF.to_le_bytes());
            code.extend_from_slice(&0xFFCu32.to_le_bytes());

            code.extend_from_slice(&[0x41, 0x80, 0xBC, 0x24]);
            code.extend_from_slice(&RSP_SYNC_OFF.to_le_bytes());
            code.push(0);
            let jne_exit = push_jcc_placeholder(code, 0x85);

            emit_static_transition(code, next_idx);

            let sync_exit_pos = code.len();
            patch_rel32_vec(code, jne_exit, sync_exit_pos);
            code.extend_from_slice(&[0x41, 0xFF, 0xA7]);
            code.extend_from_slice(&CTX_EXIT_RX_OFF.to_le_bytes());
            emit_slow_mem_stubs(code, &slow_stubs);
            return op_is_vu.len();
        }

        // 3. Branches & Jumps
        let is_ctrl = matches!(primary, 1..=7)
            || (primary == 0
                && !matches!(opcode & 0x3F, 0 | 2 | 3 | 4 | 6 | 7 | 32..=39 | 42 | 43));

        if is_ctrl {
            let delay_idx = (idx + 1) & 0x3FF;
            let delay_op = instrs[delay_idx].opcode;

            let poll = matches!(primary, 1 | 4..=7) && opcode & 0x3ff == 0x3fe;
            let cop0_delay = !matches!(primary, 2 | 3) && delay_op >> 26 == 16
                && matches!(delay_op >> 21 & 31, 0 | 4);
            let fusible_branch = match primary {
                2..=7 => true,
                1 => matches!((opcode >> 16) & 0x1F, 0 | 1 | 16 | 17),
                0 => matches!(opcode & 0x3F, 8 | 9),
                _ => false,
            } && (is_safe_delay_slot(delay_op) || cop0_delay)
                // Upstream ends the RSP burst on a taken branch to pc - 4 (2-instruction
                // polling loop, rsp_su_instructions::branch); the interpreter step sets sync_point.
                && (!poll || (primary != 1 && opcode as u16 == 0xfffe));
            #[cfg(test)]
            let fusible_branch = fusible_branch && (!(poll || cop0_delay)
                || std::env::var_os("GOPHER64_OLD_RSP_BRANCH").is_none());

            if !fusible_branch {
                if !op_is_vu.is_empty() {
                    emit_dual_issue_update(code, &op_is_vu, 0);
                    emit_static_transition(code, idx);
                    emit_slow_mem_stubs(code, &slow_stubs);
                    return op_is_vu.len() + 2; // inspected `idx` + `delay_idx`
                }
                code.extend_from_slice(&[0x4D, 0x89, 0xAC, 0x24]);
                code.extend_from_slice(&RSP_CYCLE_OFF.to_le_bytes());
                code.extend_from_slice(&[0x4C, 0x89, 0xE1, 0x44, 0x89, 0xF2, 0x48, 0xB8]);
                code.extend_from_slice(&(wrap_step_one as *const () as usize as u64).to_le_bytes());
                code.extend_from_slice(&[0xFF, 0xD0, 0x41, 0x89, 0xC6]);
                code.extend_from_slice(&[0x4D, 0x8B, 0xAC, 0x24]);
                code.extend_from_slice(&RSP_CYCLE_OFF.to_le_bytes());
                code.extend_from_slice(&[0x41, 0xFF, 0xA7]);
                code.extend_from_slice(&CTX_EXIT_RX_OFF.to_le_bytes());
                return 2;
            }

            let rs = ((opcode >> 21) & 0x1F) as usize;
            let rt = ((opcode >> 16) & 0x1F) as usize;
            let rd = ((opcode >> 11) & 0x1F) as usize;
            let imm_se32 = (opcode as u16 as i16 as i32) as u32;
            let fallthrough_idx = (idx + 2) & 0x3FF;
            let link_val = sp_pc.wrapping_add(8) & 0xFFF;

            op_is_vu.push(false);
            op_is_vu.push(is_vu_opcode(delay_op));

            match primary {
                2 | 3 => {
                    let unmasked_target =
                        (sp_pc.wrapping_add(4) & 0xF000_0000) | ((opcode & 0x03FF_FFFF) << 2);
                    let target_idx = ((unmasked_target & 0xFFC) >> 2) as usize;
                    if primary == 3 {
                        code.extend_from_slice(&[0x41, 0xC7, 0x84, 0x24]);
                        code.extend_from_slice(&gpr_disp(31).to_le_bytes());
                        code.extend_from_slice(&link_val.to_le_bytes());
                    }
                    code.extend_from_slice(&[0x41, 0xC7, 0x84, 0x24]);
                    code.extend_from_slice(&RSP_BRANCH_PC_OFF.to_le_bytes());
                    code.extend_from_slice(&unmasked_target.to_le_bytes());

                    emit_straight_line_op(code, delay_op, &mut slow_stubs);
                    emit_dual_issue_update(code, &op_is_vu, 0);
                    emit_static_transition(code, target_idx);
                }
                0 => {
                    let is_jalr = (opcode & 0x3F) == 9;
                    emit_load_gpr32_eax(code, rs);
                    code.extend_from_slice(&[0x41, 0x89, 0x84, 0x24]);
                    code.extend_from_slice(&RSP_BRANCH_PC_OFF.to_le_bytes());
                    code.extend_from_slice(&[
                        0xC1, 0xE8, 0x02, 0x25, 0xFF, 0x03, 0x00, 0x00, 0x89, 0x44, 0x24, 0x20,
                    ]);
                    if is_jalr && rd != 0 {
                        code.extend_from_slice(&[0x41, 0xC7, 0x84, 0x24]);
                        code.extend_from_slice(&gpr_disp(rd).to_le_bytes());
                        code.extend_from_slice(&link_val.to_le_bytes());
                    }

                    emit_dynamic_delay(code, &op_is_vu, delay_op, delay_idx, &mut slow_stubs);
                }
                4..=7 | 1 => {
                    let unmasked_taken = sp_pc.wrapping_add(imm_se32 << 2).wrapping_add(4);
                    let taken_idx = ((unmasked_taken & 0xFFC) >> 2) as usize;

                    let jcc_not_taken = match primary {
                        4 => {
                            emit_load_gpr32_eax(code, rs);
                            emit_load_gpr32_ecx(code, rt);
                            code.extend_from_slice(&[0x39, 0xC8]);
                            push_jcc_placeholder(code, 0x85)
                        }
                        5 => {
                            emit_load_gpr32_eax(code, rs);
                            emit_load_gpr32_ecx(code, rt);
                            code.extend_from_slice(&[0x39, 0xC8]);
                            push_jcc_placeholder(code, 0x84)
                        }
                        6 => {
                            emit_load_gpr32_eax(code, rs);
                            code.extend_from_slice(&[0x85, 0xC0]);
                            push_jcc_placeholder(code, 0x8F)
                        }
                        7 => {
                            emit_load_gpr32_eax(code, rs);
                            code.extend_from_slice(&[0x85, 0xC0]);
                            push_jcc_placeholder(code, 0x8E)
                        }
                        1 => {
                            let sub = (opcode >> 16) & 0x1F;
                            emit_load_gpr32_eax(code, rs);
                            code.extend_from_slice(&[0x85, 0xC0]);
                            if sub == 0 || sub == 16 {
                                push_jcc_placeholder(code, 0x8D)
                            } else {
                                push_jcc_placeholder(code, 0x8C)
                            }
                        }
                        _ => unreachable!(),
                    };

                    if opcode as u16 == 0xfffe {
                        // Only the taken path suspends before the slot. Resume it next burst.
                        emit_dual_issue_update(code, &op_is_vu[..op_is_vu.len() - 1], 0);
                        emit_call_wrap(code, end_poll, sp_pc);
                        code.extend_from_slice(&[0x41, 0xFF, 0xA7]);
                        code.extend_from_slice(&CTX_EXIT_RX_OFF.to_le_bytes());
                    }
                    code.extend_from_slice(&[0x41, 0xC7, 0x84, 0x24]);
                    code.extend_from_slice(&RSP_BRANCH_PC_OFF.to_le_bytes());
                    code.extend_from_slice(&unmasked_taken.to_le_bytes());
                    code.extend_from_slice(&[0xC7, 0x44, 0x24, 0x20]);
                    code.extend_from_slice(&(taken_idx as u32).to_le_bytes());
                    code.extend_from_slice(&[0xEB, 0x08]);

                    let not_taken_pos = code.len();
                    patch_rel32_vec(code, jcc_not_taken, not_taken_pos);
                    code.extend_from_slice(&[0xC7, 0x44, 0x24, 0x20]);
                    code.extend_from_slice(&(fallthrough_idx as u32).to_le_bytes());

                    if primary == 1 && matches!((opcode >> 16) & 0x1F, 16 | 17) {
                        code.extend_from_slice(&[0x41, 0xC7, 0x84, 0x24]);
                        code.extend_from_slice(&gpr_disp(31).to_le_bytes());
                        code.extend_from_slice(&link_val.to_le_bytes());
                    }

                    emit_dynamic_delay(code, &op_is_vu, delay_op, delay_idx, &mut slow_stubs);
                }
                _ => unreachable!(),
            }
            emit_slow_mem_stubs(code, &slow_stubs);
            return op_is_vu.len();
        }

        // 4. Straight-line instruction
        emit_straight_line_op(code, opcode, &mut slow_stubs);
        op_is_vu.push(is_vu_opcode(opcode));
        idx = (idx + 1) & 0x3FF;
    }

    emit_dual_issue_update(code, &op_is_vu, 0);
    emit_static_transition(code, idx);
    emit_slow_mem_stubs(code, &slow_stubs);
    op_is_vu.len()
}

#[cfg(all(target_os = "windows", target_arch = "x86_64"))]
fn emit_slow_mem_stubs(code: &mut Vec<u8>, stubs: &[SlowMemStub]) {
    for stub in stubs {
        let stub_pos = code.len();
        patch_rel32_vec(code, stub.jcc_disp_pos, stub_pos);
        emit_call_wrap(code, stub.func, stub.opcode);
        code.push(0xE9);
        let disp_pos = code.len();
        code.extend_from_slice(&[0, 0, 0, 0]);
        patch_rel32_vec(code, disp_pos, stub.resume_pos);
    }
}
