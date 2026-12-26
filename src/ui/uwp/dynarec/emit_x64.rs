// UWP-PORT: VR4300 x86_64 block compiler with register-pinned COUNT, fast ALU runs,
// scratch GPR caching, inline KSEG0 DCache lw/sw fast-paths, and inline branches. (D-26, D-28)

use crate::{device, savestates};

pub(super) const FLAG_DELAY_INLINE_DONE: u32 = 1 << 16;
pub(super) const FLAG_SAVESTATE_LOADED: u32 = 1 << 17;
pub(super) const FLAG_STOP_CHAIN: u32 = 1 << 18;
pub(super) const FLAG_PC_DIRECT: u32 = 1 << 19;
pub(super) const FLAG_LINK_BAIL: u32 = 1 << 20;
pub(super) const RETIRED_MASK: u32 = 0xFFFF;

const DCACHE_STRIDE: usize = std::mem::size_of::<device::cache::DCache>();
const DC_VALID_OFF: usize = std::mem::offset_of!(device::cache::DCache, valid);
const DC_DIRTY_OFF: usize = std::mem::offset_of!(device::cache::DCache, dirty);
const DC_TAG_OFF: usize = std::mem::offset_of!(device::cache::DCache, tag);
const DC_WORDS_OFF: usize = std::mem::offset_of!(device::cache::DCache, words);

const ICACHE_STRIDE: usize = std::mem::size_of::<device::cache::ICache>();
const IC_VALID_OFF: usize = std::mem::offset_of!(device::cache::ICache, valid);
const IC_TAG_OFF: usize = std::mem::offset_of!(device::cache::ICache, tag);

pub(super) const RUN_CTX_LINE_SIG_OFF: i32 = 24;
pub(super) const RUN_CTX_JR_CACHE_OFF: i32 = 24 + 512 * 4; // 2072

#[derive(Clone, Copy)]
pub(super) struct EmitLineGuard {
    pub line_index: u16,
    pub tag_masked: u32,
    pub words_sig32: u32,
}

#[derive(Clone, Copy)]
pub(super) struct RawLinkOut {
    pub target_pc: u64,
    pub target_phys: u64,
    pub hot_disp_off: usize,
    pub tramp_off: usize,
    pub tramp_disp_off: usize,
}

pub(super) struct EmittedBlockInfo {
    pub rust_entry_off: usize,
    pub cross_line_entry_off: usize,
    pub same_line_entry_off: usize,
    pub links: [Option<RawLinkOut>; 2],
    /// Rarely executed code, published away from the rest of the block (D-44).
    pub cold: std::ops::Range<usize>,
}

thread_local! {
    /// (disp32 offset, target offset) of every branch patched since the last `take_branches`.
    static BRANCHES: std::cell::RefCell<Vec<(usize, usize)>> = const { std::cell::RefCell::new(Vec::new()) };
}

/// Hands over the recorded branches and leaves `reuse` to record the next block.
pub(super) fn take_branches(mut reuse: Vec<(usize, usize)>) -> Vec<(usize, usize)> {
    reuse.clear();
    BRANCHES.replace(reuse)
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum BlockOp {
    // Inline 32/64-bit immediate ALU
    Addiu,
    Daddiu,
    Slti,
    Sltiu,
    Andi,
    Ori,
    Xori,
    Lui,
    // Inline constant shifts
    Sll,
    Srl,
    Sra,
    Dsll,
    Dsrl,
    Dsra,
    Dsll32,
    Dsrl32,
    Dsra32,
    // Inline variable shifts
    Sllv,
    Srlv,
    Srav,
    Dsllv,
    Dsrlv,
    Dsrav,
    // Inline register ALU & HI/LO
    Addu,
    Subu,
    Daddu,
    Dsubu,
    And,
    Or,
    Xor,
    Nor,
    Slt,
    Sltu,
    Mfhi,
    Mthi,
    Mflo,
    Mtlo,
    Sync,
    // Authoritative / hybrid helpers
    Addi,
    MulDiv,
    Load,
    Store,
    Cop0,
    Cop1,
    Cache,
    // Control flow
    Jr,
    Jalr,
    PrimaryBranch,
    RegimmBranch,
    Bc1,
}

impl BlockOp {
    pub(super) fn is_inline(self) -> bool {
        !matches!(
            self,
            BlockOp::Addi
                | BlockOp::MulDiv
                | BlockOp::Load
                | BlockOp::Store
                | BlockOp::Cop0
                | BlockOp::Cop1
                | BlockOp::Cache
                | BlockOp::Jr
                | BlockOp::Jalr
                | BlockOp::PrimaryBranch
                | BlockOp::RegimmBranch
                | BlockOp::Bc1
        )
    }

    pub(super) fn is_branch(self) -> bool {
        matches!(
            self,
            BlockOp::Jr
                | BlockOp::Jalr
                | BlockOp::PrimaryBranch
                | BlockOp::RegimmBranch
                | BlockOp::Bc1
        )
    }
}

pub(super) fn supported(opcode: u32) -> Option<BlockOp> {
    #[cfg(test)]
    {
        static OLD: std::sync::LazyLock<bool> = std::sync::LazyLock::new(|| {
            std::env::var_os("GOPHER64_OLD_OS_BLOCKS").is_some()
        });
        if (opcode >> 26 == 8 || matches!(opcode, 0x4200_0001 | 0x4200_0008 | 0x4200_0018)) && *OLD
        {
            return None;
        }
    }
    let op = match opcode >> 26 {
        0 => match opcode & 0x3F {
            0 => BlockOp::Sll,
            2 => BlockOp::Srl,
            3 => BlockOp::Sra,
            4 => BlockOp::Sllv,
            6 => BlockOp::Srlv,
            7 => BlockOp::Srav,
            8 => BlockOp::Jr,
            9 => BlockOp::Jalr,
            15 => BlockOp::Sync,
            16 => BlockOp::Mfhi,
            17 => BlockOp::Mthi,
            18 => BlockOp::Mflo,
            19 => BlockOp::Mtlo,
            20 => BlockOp::Dsllv,
            22 => BlockOp::Dsrlv,
            23 => BlockOp::Dsrav,
            24..=31 => BlockOp::MulDiv,
            // ADD/SUB (32/34) trap on overflow upstream; leave them to the interpreter.
            33 => BlockOp::Addu,
            35 => BlockOp::Subu,
            36 => BlockOp::And,
            37 => BlockOp::Or,
            38 => BlockOp::Xor,
            39 => BlockOp::Nor,
            42 => BlockOp::Slt,
            43 => BlockOp::Sltu,
            45 => BlockOp::Daddu,
            47 => BlockOp::Dsubu,
            56 => BlockOp::Dsll,
            58 => BlockOp::Dsrl,
            59 => BlockOp::Dsra,
            60 => BlockOp::Dsll32,
            62 => BlockOp::Dsrl32,
            63 => BlockOp::Dsra32,
            _ => return None,
        },
        1 => match (opcode >> 16) & 0x1F {
            0..=3 | 16..=19 => BlockOp::RegimmBranch,
            _ => return None,
        },
        2..=7 | 20..=23 => BlockOp::PrimaryBranch,
        8 => BlockOp::Addi,
        9 => BlockOp::Addiu,
        10 => BlockOp::Slti,
        11 => BlockOp::Sltiu,
        12 => BlockOp::Andi,
        13 => BlockOp::Ori,
        14 => BlockOp::Xori,
        15 => BlockOp::Lui,
        16 if matches!((opcode >> 21) & 0x1F, 0 | 1 | 4 | 5) => BlockOp::Cop0,
        // TLBR/TLBP leave mappings intact. ERET always exits through State::Exception.
        16 if matches!(opcode, 0x4200_0001 | 0x4200_0008 | 0x4200_0018) => BlockOp::Cop0,
        17 => match (opcode >> 21) & 0x1F {
            8 => BlockOp::Bc1,
            0 | 1 | 2 | 4 | 5 | 6 | 16 | 17 | 20 | 21 => BlockOp::Cop1,
            _ => return None,
        },
        25 => BlockOp::Daddiu,
        47 => BlockOp::Cache,
        26 | 27 | 32..=39 | 48 | 49 | 52 | 53 | 55 => BlockOp::Load,
        40..=46 | 56 | 57 | 60 | 61 | 63 => BlockOp::Store,
        _ => return None,
    };
    Some(op)
}

fn is_inline_branch(opcode: u32, op: BlockOp) -> bool {
    match op {
        BlockOp::Jr | BlockOp::Jalr => true,
        BlockOp::PrimaryBranch => matches!(opcode >> 26, 2..=7),
        BlockOp::RegimmBranch => matches!((opcode >> 16) & 0x1F, 0 | 1 | 16 | 17),
        _ => false,
    }
}

#[derive(Clone, Copy)]
enum InlineBranchTarget {
    Static(u64),
    RegInR9,
    Conditional { target: u64 },
}

enum ColdStub {
    /// Due event at a check whose exit is in the hot path.
    EventTo {
        jcc_patch: usize,
        exit_pos: usize,
    },    Event {
        jcc_patch: usize,
        ret_val: u32,
    },
    HelperFaultOrDiscard {
        jcc_patch: usize,
        retired: u32,
    },
    StoreAbort {
        jcc_patch: usize,
        retired: u32,
    },
    SlowAluRun {
        jcc_patch: usize,
        start_idx: usize,
        len: usize,
        resume_pos: usize,
    },
    SlowMem {
        jcc_patches: [Option<usize>; 8],
        is_store: bool,
        index: usize,
        opcode: u32,
        resume_pos: usize,
    },
    SlowCop1 {
        jcc_patch: usize,
        index: usize,
        opcode: u32,
        resume_pos: usize,
    },
    SlowCop0 {
        jcc_patches: [usize; 3],
        index: usize,
        opcode: u32,
        resume_pos: usize,
    },
    InlineBranchEvent {
        jcc_patch: usize,
        misaligned: Option<usize>,
        delay_misses: [Option<usize>; 8],
        branch_pc: u64,
        kind: InlineBranchTarget,
        retired: u32,
    },
}

struct Offsets {
    gpr: usize,
    lo: usize,
    hi: usize,
    pc: usize,
    pc_phys: usize,
    cop0_latch: usize,
    cop0_regs: usize,
    status: usize,
    cause: usize,
    count: usize,
    next_event: usize,
    mi_intr: usize,
    mi_mask: usize,
    fgr: usize,
    dcache: usize,
    icache: usize,
    running: usize,
    tlb_flat: usize,
}

impl Offsets {
    const fn get() -> Self {
        let cpu = std::mem::offset_of!(device::Device, cpu);
        let cop0 = cpu + std::mem::offset_of!(device::cpu::Cpu, cop0);
        let cop0_regs = cop0 + std::mem::offset_of!(device::cop0::Cop0, regs);
        let cop1 = cpu + std::mem::offset_of!(device::cpu::Cpu, cop1);
        let mi_regs =
            std::mem::offset_of!(device::Device, mi) + std::mem::offset_of!(device::mi::Mi, regs);
        Self {
            gpr: cpu + std::mem::offset_of!(device::cpu::Cpu, gpr),
            lo: cpu + std::mem::offset_of!(device::cpu::Cpu, lo),
            hi: cpu + std::mem::offset_of!(device::cpu::Cpu, hi),
            pc: cpu + std::mem::offset_of!(device::cpu::Cpu, pc),
            pc_phys: cpu + std::mem::offset_of!(device::cpu::Cpu, pc_phys),
            cop0_latch: cop0 + std::mem::offset_of!(device::cop0::Cop0, reg_latch),
            cop0_regs,
            status: cop0_regs + device::cop0::COP0_STATUS_REG * 8,
            cause: cop0_regs + device::cop0::COP0_CAUSE_REG * 8,
            count: cop0_regs + device::cop0::COP0_COUNT_REG * 8,
            next_event: cpu + std::mem::offset_of!(device::cpu::Cpu, next_event_count),
            mi_intr: mi_regs + device::mi::MI_INTR_REG * 4,
            mi_mask: mi_regs + device::mi::MI_INTR_MASK_REG * 4,
            fgr: cop1 + std::mem::offset_of!(device::cop1::Cop1, fgr),
            dcache: std::mem::offset_of!(device::Device, memory)
                + std::mem::offset_of!(device::memory::Memory, dcache),
            icache: std::mem::offset_of!(device::Device, memory)
                + std::mem::offset_of!(device::memory::Memory, icache),
            running: cpu + std::mem::offset_of!(device::cpu::Cpu, running),
            tlb_flat: cop0
                + std::mem::offset_of!(device::cop0::Cop0, tlb_flat)
                + std::mem::offset_of!(device::tlb::TlbFlat, base),
        }
    }
}

// --- 5-slot intra-run scratch GPR cache (uses r8, r9, r10, r11, rdx; rax/rcx remain free temps) ---

#[derive(Clone, Copy)]
enum HostScratch {
    R8,
    R9,
    R10,
    R11,
    Rdx,
}

const SCRATCH_SLOTS: [HostScratch; 5] = [
    HostScratch::R8,
    HostScratch::R9,
    HostScratch::R10,
    HostScratch::R11,
    HostScratch::Rdx,
];

struct RunRegCache {
    guest_to_slot: [u8; 32], // u8::MAX if unmapped
    slot_guest: [u8; 5],     // 0 if unused
    loaded: [bool; 5],
    dirty: [bool; 5],
}

impl RunRegCache {
    fn empty() -> Self {
        Self {
            guest_to_slot: [u8::MAX; 32],
            slot_guest: [0; 5],
            loaded: [false; 5],
            dirty: [false; 5],
        }
    }

    fn build_for_slice(words: &[u32]) -> Self {
        let mut counts = [0u16; 32];
        for &opcode in words {
            let Some(op) = supported(opcode) else {
                continue;
            };
            let rs = ((opcode >> 21) & 0x1F) as usize;
            let rt = ((opcode >> 16) & 0x1F) as usize;
            let rd = ((opcode >> 11) & 0x1F) as usize;
            match op {
                BlockOp::Sync => {}
                BlockOp::Lui => counts[rt] += 1,
                BlockOp::Addiu
                | BlockOp::Daddiu
                | BlockOp::Andi
                | BlockOp::Ori
                | BlockOp::Xori
                | BlockOp::Slti
                | BlockOp::Sltiu => {
                    counts[rs] += 1;
                    counts[rt] += 1;
                }
                BlockOp::Sll
                | BlockOp::Srl
                | BlockOp::Sra
                | BlockOp::Dsll
                | BlockOp::Dsrl
                | BlockOp::Dsra
                | BlockOp::Dsll32
                | BlockOp::Dsrl32
                | BlockOp::Dsra32 => {
                    counts[rt] += 1;
                    counts[rd] += 1;
                }
                BlockOp::Mfhi | BlockOp::Mflo => counts[rd] += 1,
                BlockOp::Mthi | BlockOp::Mtlo => counts[rs] += 1,
                _ => {
                    counts[rs] += 1;
                    counts[rt] += 1;
                    counts[rd] += 1;
                }
            }
        }
        counts[0] = 0;

        let mut cache = Self::empty();
        for (slot_idx, slot_guest) in cache.slot_guest.iter_mut().enumerate() {
            let mut best_reg = 0usize;
            let mut best_cnt = 1u16; // Only cache registers touched >= 2 times in the run!
            for (g, &c) in counts.iter().enumerate().skip(1) {
                if c > best_cnt {
                    best_cnt = c;
                    best_reg = g;
                }
            }
            if best_reg == 0 {
                break;
            }
            counts[best_reg] = 0;
            *slot_guest = best_reg as u8;
            cache.guest_to_slot[best_reg] = slot_idx as u8;
        }
        cache
    }

    fn ensure_loaded(&mut self, code: &mut Vec<u8>, slot: usize, gpr_offset: usize) {
        if self.loaded[slot] {
            return;
        }
        let guest = self.slot_guest[slot] as usize;
        let disp = gpr_offset + guest * 8;
        match SCRATCH_SLOTS[slot] {
            HostScratch::R8 => code.extend_from_slice(&[0x4D, 0x8B, 0x84, 0x24]),
            HostScratch::R9 => code.extend_from_slice(&[0x4D, 0x8B, 0x8C, 0x24]),
            HostScratch::R10 => code.extend_from_slice(&[0x4D, 0x8B, 0x94, 0x24]),
            HostScratch::R11 => code.extend_from_slice(&[0x4D, 0x8B, 0x9C, 0x24]),
            HostScratch::Rdx => code.extend_from_slice(&[0x49, 0x8B, 0x94, 0x24]),
        }
        emit_disp32(code, disp);
        self.loaded[slot] = true;
    }

    fn flush_dirty(&self, code: &mut Vec<u8>, gpr_offset: usize) {
        for (slot, &host) in SCRATCH_SLOTS.iter().enumerate() {
            if !self.dirty[slot] {
                continue;
            }
            let guest = self.slot_guest[slot] as usize;
            let disp = gpr_offset + guest * 8;
            match host {
                HostScratch::R8 => code.extend_from_slice(&[0x4D, 0x89, 0x84, 0x24]),
                HostScratch::R9 => code.extend_from_slice(&[0x4D, 0x89, 0x8C, 0x24]),
                HostScratch::R10 => code.extend_from_slice(&[0x4D, 0x89, 0x94, 0x24]),
                HostScratch::R11 => code.extend_from_slice(&[0x4D, 0x89, 0x9C, 0x24]),
                HostScratch::Rdx => code.extend_from_slice(&[0x49, 0x89, 0x94, 0x24]),
            }
            emit_disp32(code, disp);
        }
    }
}

#[inline]
fn resolve_static_link_phys(block_pc: u64, block_phys: u64, target_pc: u64) -> Option<u64> {
    if (target_pc ^ (block_pc & !0xFFF)) < 0x1000 {
        Some((block_phys & !0xFFF) | (target_pc & 0xFFF))
    } else if (target_pc & 0xFFFF_FFFF_E000_0000) == 0xFFFF_FFFF_8000_0000 {
        Some(target_pc & 0x1FFF_FFFF)
    } else {
        None
    }
}

/// Restores the condition (r8) or register target (r9) saved in r10 around a memory delay slot.
fn emit_restore_branch(code: &mut Vec<u8>, kind: InlineBranchTarget) {
    match kind {
        InlineBranchTarget::Conditional { .. } => code.extend_from_slice(&[0x4D, 0x89, 0xD0]), // mov r8, r10
        InlineBranchTarget::RegInR9 => code.extend_from_slice(&[0x4D, 0x89, 0xD1]), // mov r9, r10
        InlineBranchTarget::Static(_) => {}
    }
}

/// Jumps to the `jr_cache` block for the guest PC in r9. Returns the patches taken on a miss.
fn emit_jr_cache_jump(code: &mut Vec<u8>, retired: u32) -> [usize; 2] {
    code.extend_from_slice(&[0x81, 0xFB, 0x00, 0x00, 0x01, 0x00]); // cmp ebx, 65536
    let jae_miss = emit_jae_placeholder(code);
    code.extend_from_slice(&[
        0x4C, 0x89, 0xC8, // mov rax, r9
        0x48, 0xC1, 0xE8, 0x02, // shr rax, 2
        0x25, 0xFF, 0x03, 0x00, 0x00, // and eax, 0x3FF
        0xC1, 0xE0, 0x04, // shl eax, 4
        0x4D, 0x39, 0x8C, 0x07, // cmp [r15 + rax + RUN_CTX_JR_CACHE_OFF], r9
    ]);
    code.extend_from_slice(&RUN_CTX_JR_CACHE_OFF.to_le_bytes());
    let jne_miss = emit_jnz_placeholder(code);
    code.extend_from_slice(&[0x49, 0x8B, 0x8C, 0x07]); // mov rcx, [r15 + rax + RUN_CTX_JR_CACHE_OFF + 8]
    code.extend_from_slice(&(RUN_CTX_JR_CACHE_OFF + 8).to_le_bytes());
    code.extend_from_slice(&[0x81, 0xC3]); // add ebx, retired
    code.extend_from_slice(&retired.to_le_bytes());
    code.extend_from_slice(&[0xFF, 0xE1]); // jmp rcx -> target's `cross_line_entry`!
    [jae_miss, jne_miss]
}

pub(super) fn emit_block(
    code: &mut Vec<u8>,
    pc: u64,
    phys_address: u64,
    words: &[u32],
    line_guards: &[EmitLineGuard],
) -> EmittedBlockInfo {
    let off = Offsets::get();
    let mut cold_stubs: Vec<ColdStub> = Vec::with_capacity(words.len() * 2);
    let mut bail_jumps: Vec<usize> = Vec::with_capacity(2);
    let mut out_link_reqs: [Option<(u64, u64, u32, usize)>; 2] = [None, None];
    let mut link_return_pos: [usize; 2] = [0, 0];

    // 1. `cross_line_entry` (offset 0): branchless `xor + or` validation -> ONE single `jnz bail_pos`
    //    so Zen 2's BTB sees only 1 never-taken branch instead of 7..25 branches!
    let cross_line_entry_off = code.len();
    if !line_guards.is_empty() {
        // movzx ecx, byte ptr [r12 + running]; xor ecx, 1
        code.extend_from_slice(&[0x41, 0x0F, 0xB6, 0x8C, 0x24]);
        emit_disp32(code, off.running);
        code.extend_from_slice(&[0x83, 0xF1, 0x01]);

        for lg in line_guards {
            let line_base = off.icache + (lg.line_index as usize) * ICACHE_STRIDE;
            // movzx eax, byte ptr [r12 + valid]; xor eax, 1; or ecx, eax
            code.extend_from_slice(&[0x41, 0x0F, 0xB6, 0x84, 0x24]);
            emit_disp32(code, line_base + IC_VALID_OFF);
            code.extend_from_slice(&[0x83, 0xF0, 0x01, 0x09, 0xC1]);

            // mov eax, [r12 + tag]; and eax, 0x1FFF_FFFC; xor eax, tag_masked; or ecx, eax
            code.extend_from_slice(&[0x41, 0x8B, 0x84, 0x24]);
            emit_disp32(code, line_base + IC_TAG_OFF);
            code.extend_from_slice(&[0x25, 0xFC, 0xFF, 0xFF, 0x1F, 0x35]);
            code.extend_from_slice(&lg.tag_masked.to_le_bytes());
            code.extend_from_slice(&[0x09, 0xC1]);

            // mov eax, [r15 + RUN_CTX_LINE_SIG_OFF + line*4]; xor eax, words_sig32; or ecx, eax
            let sig_disp = RUN_CTX_LINE_SIG_OFF + i32::from(lg.line_index) * 4;
            code.extend_from_slice(&[0x41, 0x8B, 0x87]);
            code.extend_from_slice(&sig_disp.to_le_bytes());
            code.push(0x35);
            code.extend_from_slice(&lg.words_sig32.to_le_bytes());
            code.extend_from_slice(&[0x09, 0xC1]);
        }
        bail_jumps.push(emit_jnz_placeholder(code)); // ONE single branch for the entire guard!
    }

    // 2. `same_line_entry`: zero I-Cache loads when predecessor already proved this exact 32B line!
    let same_line_entry_off = code.len();
    if !line_guards.is_empty() {
        code.extend_from_slice(&[0x41, 0x80, 0xBC, 0x24]);
        emit_disp32(code, off.running);
        code.push(0);
        bail_jumps.push(emit_je_placeholder(code));
        code.extend_from_slice(&[0x41, 0xFF, 0x47, 0x10]); // inc dword ptr [r15 + 16]
    }
    code.push(0xE9);
    let same_to_body_jmp = code.len();
    code.extend_from_slice(&0u32.to_le_bytes());

    // 3. `rust_entry` (`NativeBlock` `fn_ptr`): falls straight into `self_loop_top` with zero jumps!
    while !code.len().is_multiple_of(16) {
        code.push(0xCC);
    }
    let rust_entry_off = code.len();
    code.extend_from_slice(&[
        0x41, 0x54, // push r12
        0x41, 0x55, // push r13
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x53, // push rbx
        0x48, 0x83, 0xEC, 0x20, // sub rsp, 32
        0x49, 0x89, 0xCC, // mov r12, rcx
        0x49, 0x89, 0xD7, // mov r15, rdx
        0x41, 0xC7, 0x47, 0x10, 0x01, 0x00, 0x00, 0x00, // mov dword ptr [r15 + 16], 1
        0x31, 0xDB, // xor ebx, ebx
    ]);
    emit_load_r13_r14(code, &off);

    let self_loop_top = code.len();
    patch_rel32(code, same_to_body_jmp, self_loop_top);

    let mut delay_flag: u32 = 0;
    let mut in_delay_slot = false;
    let mut broke_path_a = false;
    let mut final_retired = words.len() as u32;
    let mut epilogue_jumps = Vec::new();
    let mut cursor = 0usize;

    #[cfg(test)]
    static OLD_DELAY_LINK: std::sync::LazyLock<bool> = std::sync::LazyLock::new(|| {
        std::env::var_os("GOPHER64_OLD_DELAY_LINK").is_some()
    });
    #[cfg(test)]
    let link_delay = !*OLD_DELAY_LINK;
    #[cfg(not(test))]
    let link_delay = true;
    #[cfg(test)]
    static OLD_CONDITIONAL_SLOT: std::sync::LazyLock<bool> = std::sync::LazyLock::new(|| {
        std::env::var_os("GOPHER64_OLD_CONDITIONAL_SLOT").is_some()
    });
    #[cfg(test)]
    let conditional_slot = !*OLD_CONDITIONAL_SLOT;
    #[cfg(not(test))]
    let conditional_slot = true;
    while cursor < words.len() {
        let opcode = words[cursor];
        let op = supported(opcode).expect("cached block opcode must be supported");

        let primary = opcode >> 26;
        let sign_likely = link_delay && primary == 1 && matches!((opcode >> 16) & 31, 2 | 3);
        let zero_likely = matches!(primary, 22 | 23) && !super::jit::d39_off("likely");
        let likely = !in_delay_slot && (matches!(primary, 20 | 21) || sign_likely || zero_likely)
            && (!cfg!(test) || std::env::var_os("GOPHER64_OLD_CPU_BRANCH").is_none());
        // Untaken BEQL/BNEL annuls the delay slot, including any memory access or exception.
        if likely {
            let rs = ((opcode >> 21) & 31) as usize;
            let rt = ((opcode >> 16) & 31) as usize;
            emit_load_gpr64_mem(code, rs, off.gpr);
            if rt == 0 || sign_likely || zero_likely {
                code.extend_from_slice(&[0x48, 0x85, 0xC0]); // test rax, rax
            } else {
                code.extend_from_slice(&[0x49, 0x3B, 0x84, 0x24]); // cmp rax, [r12 + rt]
                emit_disp32(code, off.gpr + rt * 8);
            }
            let taken = if sign_likely {
                code.extend_from_slice(&[0x0F, if rt == 2 { 0x88 } else { 0x89 }]); // js / jns
                code.extend_from_slice(&[0; 4]);
                code.len() - 4
            } else if zero_likely {
                code.extend_from_slice(&[0x0F, if primary == 22 { 0x8E } else { 0x8F }]); // jle / jg
                code.extend_from_slice(&[0; 4]);
                code.len() - 4
            } else if primary == 20 {
                emit_je_placeholder(code)
            } else {
                emit_jnz_placeholder(code)
            };
            let retired = cursor as u32 + 1;
            let next = pc.wrapping_add(cursor as u64 * 4 + 8);
            code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
            if let Some(phys) = resolve_static_link_phys(pc, phys_address, next) {
                code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
                let due = emit_ja_placeholder(code);
                code.extend_from_slice(&[0xE9, 0, 0, 0, 0]);
                out_link_reqs[1] = Some((next, phys, retired, code.len() - 4));
                link_return_pos[1] = code.len();
                cold_stubs.push(ColdStub::EventTo { jcc_patch: due, exit_pos: link_return_pos[1] });
            }
            code.extend_from_slice(&[0x48, 0xB8]);
            code.extend_from_slice(&next.to_le_bytes());
            code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]);
            emit_disp32(code, off.pc);
            code.push(0xB8);
            code.extend_from_slice(&(retired | FLAG_PC_DIRECT).to_le_bytes());
            emit_jmp(code, &mut epilogue_jumps);
            let taken_pos = code.len();
            patch_rel32(code, taken, taken_pos);
        }

        // Path A: Fused inline branch + inline ALU delay slot (zero C calls, branchless PC select).
        // A likely branch reaching this point is taken. Static targets survive DCache scratch use.
        let wide_slots = !super::jit::d39_off("slots");
        // Only a branch to itself with a nop slot takes the idle-loop skip.
        let maybe_idle = opcode as u16 == 0xffff
            && (!wide_slots || words.get(cursor + 1).is_none_or(|&slot| slot == 0));
        let taken_likely = link_delay && likely && !maybe_idle;
        let memory_slot = taken_likely || matches!(primary, 2 | 3)
            || (conditional_slot && matches!(primary, 4..=7) && !maybe_idle)
            || (wide_slots && is_inline_branch(opcode, op));
        if !in_delay_slot
            && cursor + 1 < words.len()
            && (taken_likely || is_inline_branch(opcode, op))
            && (supported(words[cursor + 1]).is_some_and(BlockOp::is_inline)
                || (link_delay && memory_slot && (matches!(words[cursor + 1] >> 26, 35 | 43)
                        || (wide_slots && matches!(words[cursor + 1] >> 26, 32 | 33 | 36 | 37 | 39 | 40 | 41 | 55 | 63)))))
        {
            let branch_pc = pc + cursor as u64 * 4;
            let delay_word = words[cursor + 1];
            let delay_op = supported(delay_word).unwrap();
            let retired_branch = (cursor + 1) as u32;
            let retired_done = (cursor + 2) as u32;

            let target_kind = if taken_likely {
                let delta = (opcode as i16 as i64 as u64) << 2;
                InlineBranchTarget::Static(branch_pc.wrapping_add(4).wrapping_add(delta))
            } else {
                emit_inline_branch_eval(code, op, opcode, branch_pc, delay_word, &off)
            };

            // Cycle + event check after branch (before delay slot).
            code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
            code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
            let branch_ev_patch = emit_ja_placeholder(code);
            // `jr`/`jalr` to a misaligned target must fault after the slot, in the interpreter.
            let misaligned = matches!(target_kind, InlineBranchTarget::RegInR9).then(|| {
                code.extend_from_slice(&[0x41, 0xF6, 0xC1, 0x03]); // test r9b, 3
                emit_jnz_placeholder(code)
            });
            let mut delay_misses = [None; 8];
            if delay_op.is_inline() {
                // Execute inline ALU delay slot (uses only rax/rcx, preserving r8b/r9).
                let mut no_cache = RunRegCache::empty();
                emit_inline_op(code, delay_op, delay_word, &off, &mut no_cache);
            } else {
                // On a miss retire only the branch. The CPU loop executes the pending slot once.
                // The cache probe uses r8 and r9. Save the condition or target before the slot runs.
                match target_kind {
                    InlineBranchTarget::Conditional { .. } => {
                        code.extend_from_slice(&[0x4D, 0x89, 0xC2]); // mov r10, r8
                    }
                    InlineBranchTarget::RegInR9 => {
                        code.extend_from_slice(&[0x4D, 0x89, 0xCA]); // mov r10, r9
                    }
                    InlineBranchTarget::Static(_) => {}
                }
                delay_misses = emit_inline_dcache_mem(code, delay_word, &off);
                emit_restore_branch(code, target_kind);
                if delay_op == BlockOp::Load {
                    // One extra read cycle per word.
                    let words_read = if delay_word >> 26 == 55 { 2 } else { 1 };
                    code.extend_from_slice(&[0x49, 0x83, 0xC5, words_read]); // add r13, words_read
                }
            }
            cold_stubs.push(ColdStub::InlineBranchEvent {
                jcc_patch: branch_ev_patch,
                misaligned,
                delay_misses,
                branch_pc,
                kind: target_kind,
                retired: retired_branch,
            });

            // Fast in-register self-loop backedge when branch targets `pc` (tight polling/memcpy/math loops)!
            if matches!(
                target_kind,
                InlineBranchTarget::Static(t) | InlineBranchTarget::Conditional { target: t } if t == pc
            ) {
                delay_flag = FLAG_PC_DIRECT;
                broke_path_a = true;
                final_retired = retired_done;
                code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
                let ev_due_patch = emit_ja_placeholder(code);

                if let InlineBranchTarget::Conditional { .. } = target_kind {
                    code.extend_from_slice(&[0x45, 0x84, 0xC0]); // test r8b, r8b
                    let not_taken_patch = emit_je_placeholder(code);

                    // Taken & no event due: stay inside native x86 loop up to 65,536 retired insns!
                    code.extend_from_slice(&[0x81, 0xC3]); // add ebx, retired_done
                    code.extend_from_slice(&retired_done.to_le_bytes());
                    code.extend_from_slice(&[0x81, 0xFB, 0x00, 0x00, 0x01, 0x00]); // cmp ebx, 65536
                    code.extend_from_slice(&[0x0F, 0x82]); // jb self_loop_top
                    let jb_patch = code.len();
                    code.extend_from_slice(&0u32.to_le_bytes());
                    patch_rel32(code, jb_patch, self_loop_top);

                    // Cap reached while taken: commit pc and exit cleanly (subtract last add since normal_ret includes retired_done).
                    code.extend_from_slice(&[0x81, 0xEB]); // sub ebx, retired_done
                    code.extend_from_slice(&retired_done.to_le_bytes());
                    let fallthrough = branch_pc.wrapping_add(8);
                    let exit_phys = resolve_static_link_phys(pc, phys_address, fallthrough)
                        .filter(|_| !super::jit::d39_off("links"));
                    if let Some(phys) = exit_phys {
                        // Loop finished: link straight to the code after it.
                        code.extend_from_slice(&[0xE9, 0, 0, 0, 0]); // jmp settle
                        let settle_patch = code.len() - 4;
                        let not_taken_pos = code.len();
                        patch_rel32(code, not_taken_patch, not_taken_pos);
                        code.extend_from_slice(&[0xE9, 0, 0, 0, 0]);
                        out_link_reqs[0] = Some((fallthrough, phys, retired_done, code.len() - 4));
                        link_return_pos[0] = code.len();
                        let settle_pos = code.len();
                        patch_rel32(code, settle_patch, settle_pos);
                    }
                    let settle_pos = code.len();
                    cold_stubs.push(ColdStub::EventTo { jcc_patch: ev_due_patch, exit_pos: settle_pos });
                    if exit_phys.is_none() {
                        patch_rel32(code, not_taken_patch, settle_pos);
                    }

                    code.extend_from_slice(&[0x48, 0xB8]); // mov rax, fallthrough
                    code.extend_from_slice(&fallthrough.to_le_bytes());
                    code.extend_from_slice(&[0x48, 0xB9]); // mov rcx, pc
                    code.extend_from_slice(&pc.to_le_bytes());
                    code.extend_from_slice(&[
                        0x45, 0x84, 0xC0, // test r8b, r8b
                        0x48, 0x0F, 0x45, 0xC1, // cmovne rax, rcx
                        0x49, 0x89, 0x84, 0x24, // mov [r12 + pc], rax
                    ]);
                    emit_disp32(code, off.pc);
                } else {
                    // Unconditional static self-loop (j pc; delay_alu): loop until event due or 65,536 insns!
                    code.extend_from_slice(&[0x81, 0xC3]); // add ebx, retired_done
                    code.extend_from_slice(&retired_done.to_le_bytes());
                    code.extend_from_slice(&[0x81, 0xFB, 0x00, 0x00, 0x01, 0x00]); // cmp ebx, 65536
                    code.extend_from_slice(&[0x0F, 0x82]); // jb self_loop_top
                    let jb_patch = code.len();
                    code.extend_from_slice(&0u32.to_le_bytes());
                    patch_rel32(code, jb_patch, self_loop_top);

                    code.extend_from_slice(&[0x81, 0xEB]); // sub ebx, retired_done
                    code.extend_from_slice(&retired_done.to_le_bytes());
                    let settle_pos = code.len();
                    cold_stubs.push(ColdStub::EventTo { jcc_patch: ev_due_patch, exit_pos: settle_pos });
                    code.extend_from_slice(&[0x48, 0xB8]); // mov rax, pc
                    code.extend_from_slice(&pc.to_le_bytes());
                    code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]); // mov [r12 + pc], rax
                    emit_disp32(code, off.pc);
                }
                break;
            }

            delay_flag = FLAG_PC_DIRECT;
            broke_path_a = true;
            final_retired = retired_done;
            code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
            code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
            let ja_commit_ev = emit_ja_placeholder(code); // event due -> skip link & commit PC!

            // Direct RW Block-Linking hook(s) BEFORE committing `device.cpu.pc` (zero dead PC/pc_phys stores when linked!)
            match target_kind {
                InlineBranchTarget::Static(target) => {
                    if let Some(t_phys) = resolve_static_link_phys(pc, phys_address, target) {
                        code.extend_from_slice(&[0xE9, 0, 0, 0, 0]);
                        let disp_off = code.len() - 4;
                        out_link_reqs[0] = Some((target, t_phys, retired_done, disp_off));
                    }
                    // A TLB-mapped target on another page has no fixed physical address to link.
                    let lookup_misses = (out_link_reqs[0].is_none()
                        && super::jit::is_mapped(target))
                    .then(|| {
                        code.extend_from_slice(&[0x49, 0xB9]); // mov r9, target
                        code.extend_from_slice(&target.to_le_bytes());
                        emit_jr_cache_jump(code, retired_done)
                    });
                    let commit_pos = code.len();
                    for miss in lookup_misses.into_iter().flatten() {
                        patch_rel32(code, miss, commit_pos);
                    }
                    cold_stubs.push(ColdStub::EventTo { jcc_patch: ja_commit_ev, exit_pos: commit_pos });
                    link_return_pos[0] = commit_pos;
                    code.extend_from_slice(&[0x48, 0xB8]);
                    code.extend_from_slice(&target.to_le_bytes());
                    code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]);
                    emit_disp32(code, off.pc);
                }
                InlineBranchTarget::RegInR9 => {
                    // Fast in-JIT `jr $ra` / `jr` / `jalr` lookup via 1,024-entry `jr_cache` in `r15`!
                    let [jae_commit, jne_commit] = emit_jr_cache_jump(code, retired_done);

                    let commit_pos = code.len();
                    cold_stubs.push(ColdStub::EventTo { jcc_patch: ja_commit_ev, exit_pos: commit_pos });
                    patch_rel32(code, jae_commit, commit_pos);
                    patch_rel32(code, jne_commit, commit_pos);
                    code.extend_from_slice(&[0x4D, 0x89, 0x8C, 0x24]); // mov [r12 + pc], r9
                    emit_disp32(code, off.pc);
                }
                InlineBranchTarget::Conditional { target } => {
                    let fallthrough = branch_pc.wrapping_add(8);
                    let ft_phys = resolve_static_link_phys(pc, phys_address, fallthrough);
                    let tk_phys = resolve_static_link_phys(pc, phys_address, target);
                    let lookup_taken =
                        tk_phys.is_none() && super::jit::is_mapped(target) && !super::jit::d39_off("links");
                    if ft_phys.is_some() || tk_phys.is_some() || lookup_taken {
                        code.extend_from_slice(&[0x45, 0x84, 0xC0]); // test r8b, r8b
                        let jnz_taken = emit_jnz_placeholder(code);
                        if let Some(p0) = ft_phys {
                            code.extend_from_slice(&[0xE9, 0, 0, 0, 0]);
                            out_link_reqs[0] =
                                Some((fallthrough, p0, retired_done, code.len() - 4));
                        }
                        code.push(0xE9);
                        let jmp_commit = code.len();
                        code.extend_from_slice(&0u32.to_le_bytes());
                        let taken_pos = code.len();
                        patch_rel32(code, jnz_taken, taken_pos);
                        if let Some(p1) = tk_phys {
                            code.extend_from_slice(&[0xE9, 0, 0, 0, 0]);
                            out_link_reqs[1] = Some((target, p1, retired_done, code.len() - 4));
                        }
                        let lookup_misses = lookup_taken.then(|| {
                            code.extend_from_slice(&[0x49, 0xB9]); // mov r9, target
                            code.extend_from_slice(&target.to_le_bytes());
                            emit_jr_cache_jump(code, retired_done)
                        });
                        let commit_pos = code.len();
                        for miss in lookup_misses.into_iter().flatten() {
                            patch_rel32(code, miss, commit_pos);
                        }
                        patch_rel32(code, jmp_commit, commit_pos);
                        cold_stubs.push(ColdStub::EventTo { jcc_patch: ja_commit_ev, exit_pos: commit_pos });
                        link_return_pos[0] = commit_pos;
                        link_return_pos[1] = commit_pos;
                    } else {
                        let commit_pos = code.len();
                        cold_stubs.push(ColdStub::EventTo { jcc_patch: ja_commit_ev, exit_pos: commit_pos });
                    }
                    code.extend_from_slice(&[0x48, 0xB8]); // mov rax, fallthrough
                    code.extend_from_slice(&fallthrough.to_le_bytes());
                    code.extend_from_slice(&[0x48, 0xB9]); // mov rcx, target
                    code.extend_from_slice(&target.to_le_bytes());
                    code.extend_from_slice(&[
                        0x45, 0x84, 0xC0, // test r8b, r8b
                        0x48, 0x0F, 0x45, 0xC1, // cmovne rax, rcx
                        0x49, 0x89, 0x84, 0x24, // mov [r12 + pc], rax
                    ]);
                    emit_disp32(code, off.pc);
                }
            }
            break;
        }

        // Path B: Event-free multi-instruction inline ALU run with scratch GPR caching.
        if !in_delay_slot && op.is_inline() {
            let mut run_len = 1usize;
            while cursor + run_len < words.len()
                && supported(words[cursor + run_len]).is_some_and(BlockOp::is_inline)
            {
                run_len += 1;
            }
            if run_len >= 2 {
                // lea rax, [r13 + run_len]; cmp rax, r14; ja slow_alu_run
                code.extend_from_slice(&[0x49, 0x8D, 0x85]);
                code.extend_from_slice(&(run_len as i32).to_le_bytes());
                code.extend_from_slice(&[0x4C, 0x39, 0xF0]); // cmp rax, r14
                let slow_patch = emit_ja_placeholder(code);

                let slice = &words[cursor..cursor + run_len];
                let mut reg_cache = RunRegCache::build_for_slice(slice);
                for &w in slice {
                    let sub_op = supported(w).unwrap();
                    emit_inline_op(code, sub_op, w, &off, &mut reg_cache);
                }
                reg_cache.flush_dirty(code, off.gpr);
                code.extend_from_slice(&[0x49, 0x83, 0xC5, run_len as u8]); // add r13, run_len

                let resume_pos = code.len();
                cold_stubs.push(ColdStub::SlowAluRun {
                    jcc_patch: slow_patch,
                    start_idx: cursor,
                    len: run_len,
                    resume_pos,
                });
                cursor += run_len;
                continue;
            }
        }

        // Path C: Inline KSEG0 DCache hit fast-path for lb/lh/lw/lbu/lhu/lwu/ld/sb/sh/sw/sd/lwc1/swc1.
        if !in_delay_slot
            && matches!(
                opcode >> 26,
                32 | 33 | 35 | 36 | 37 | 39 | 40 | 41 | 43 | 49 | 55 | 57 | 63
            )
        {
            let is_store = matches!(opcode >> 26, 40 | 41 | 43 | 57 | 63);
            let retired = (cursor + 1) as u32;
            let jcc_patches = emit_inline_dcache_mem(code, opcode, &off);

            // Load hit: 1 cache cycle per word read + 1 retirement cycle; store hit: retirement only.
            let hit_cycles: u8 = match opcode >> 26 {
                55 => 3,
                40 | 41 | 43 | 57 | 63 => 1,
                _ => 2,
            };
            code.extend_from_slice(&[0x49, 0x83, 0xC5, hit_cycles]); // add r13, hit_cycles
            code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
            let ev_patch = emit_ja_placeholder(code);
            cold_stubs.push(ColdStub::Event {
                jcc_patch: ev_patch,
                ret_val: retired,
            });
            let resume_pos = code.len();
            cold_stubs.push(ColdStub::SlowMem {
                jcc_patches,
                is_store,
                index: cursor,
                opcode,
                resume_pos,
            });
            cursor += 1;
            continue;
        }

        // Path C2: Inline SSE2 single-precision COP1 (mfc1, mtc1, add.s, sub.s, mul.s, div.s, sqrt.s, abs.s, mov.s, neg.s).
        if !in_delay_slot
            && op == BlockOp::Cop1
            && let Some((cu1_patch, total_cycles)) = emit_inline_cop1(code, opcode, &off)
        {
            let retired = (cursor + 1) as u32;
            if total_cycles == 1 {
                code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
            } else {
                code.extend_from_slice(&[0x49, 0x83, 0xC5, total_cycles]); // add r13, total_cycles
            }
            code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
            let ev_patch = emit_ja_placeholder(code);
            cold_stubs.push(ColdStub::Event {
                jcc_patch: ev_patch,
                ret_val: retired,
            });
            let resume_pos = code.len();
            cold_stubs.push(ColdStub::SlowCop1 {
                jcc_patch: cu1_patch,
                index: cursor,
                opcode,
                resume_pos,
            });
            cursor += 1;
            continue;
        }

        // Path C3: Inline COP0 mfc0/dmfc0 & fast-path mtc0 Status (__osDisableInt / __osRestoreInt / osGetCount).
        if !in_delay_slot && op == BlockOp::Cop0 {
            let retired = (cursor + 1) as u32;
            if emit_inline_mfc0(code, opcode, &off) {
                code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
                let ev_patch = emit_ja_placeholder(code);
                cold_stubs.push(ColdStub::Event {
                    jcc_patch: ev_patch,
                    ret_val: retired,
                });
                cursor += 1;
                continue;
            }
            if let Some(jcc_patches) = emit_inline_mtc0_status(code, opcode, &off) {
                code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
                let ev_patch = emit_ja_placeholder(code);
                cold_stubs.push(ColdStub::Event {
                    jcc_patch: ev_patch,
                    ret_val: retired,
                });
                let resume_pos = code.len();
                cold_stubs.push(ColdStub::SlowCop0 {
                    jcc_patches,
                    index: cursor,
                    opcode,
                    resume_pos,
                });
                cursor += 1;
                continue;
            }
        }

        // Path D: General single-instruction path (1-op ALU, non-lw/sw mem, mul/div, cop0/1, branch-likely, etc.).
        let retired = (cursor + 1) as u32;
        let instruction_pc = pc + cursor as u64 * 4;
        let instruction_phys = phys_address + cursor as u64 * 4;

        if op.is_inline() {
            let mut no_cache = RunRegCache::empty();
            emit_inline_op(code, op, opcode, &off, &mut no_cache);
        } else if op == BlockOp::MulDiv {
            emit_spill_r13(code, &off);
            emit_call_arg(code, block_muldiv as *const () as usize as u64, opcode);
            emit_load_r13_r14(code, &off);
        } else {
            // Delay-slot loads/stores: inline DCache hit, helper only on miss/fault (Path C is non-delay only).
            let mut dcache_skip: Option<usize> = None;
            if in_delay_slot
                && matches!(
                    opcode >> 26,
                    32 | 33 | 35 | 36 | 37 | 39 | 40 | 41 | 43 | 49 | 55 | 57 | 63
                )
            {
                let patches = emit_inline_dcache_mem(code, opcode, &off);
                // Hit cost minus the shared retirement `inc r13` below (matches Path C).
                let extra: u8 = match opcode >> 26 {
                    55 => 2,
                    40 | 41 | 43 | 57 | 63 => 0,
                    _ => 1,
                };
                if extra != 0 {
                    code.extend_from_slice(&[0x49, 0x83, 0xC5, extra]); // add r13, extra
                }
                code.push(0xE9);
                dcache_skip = Some(code.len());
                code.extend_from_slice(&0u32.to_le_bytes());
                let slow = code.len();
                for p in patches.into_iter().flatten() {
                    patch_rel32(code, p, slow);
                }
            }
            emit_spill_r13(code, &off);
            emit_store_pc(code, &off, instruction_pc, instruction_phys);
            emit_call_arg(code, helper_for(op), opcode);
            if helper_writes_gpr0(op, opcode) {
                emit_clear_gpr0(code, off.gpr);
            }
            emit_load_r13_r14(code, &off);
            code.extend_from_slice(&[0x84, 0xC0]); // test al, al
            let jnz_patch = emit_jnz_placeholder(code);
            cold_stubs.push(if matches!(op, BlockOp::Store | BlockOp::Cache) {
                ColdStub::StoreAbort {
                    jcc_patch: jnz_patch,
                    retired,
                }
            } else {
                ColdStub::HelperFaultOrDiscard {
                    jcc_patch: jnz_patch,
                    retired,
                }
            });
            if let Some(p) = dcache_skip {
                let done = code.len();
                patch_rel32(code, p, done);
            }
        }

        code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
        code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
        let ev_patch = emit_ja_placeholder(code);
        cold_stubs.push(ColdStub::Event {
            jcc_patch: ev_patch,
            ret_val: retired | delay_flag,
        });

        if op.is_branch() && cursor + 1 < words.len() {
            let delay_op =
                supported(words[cursor + 1]).expect("delay slot opcode must be supported");
            if delay_op.is_inline() {
                delay_flag = FLAG_DELAY_INLINE_DONE;
            } else {
                emit_call_no_arg(code, block_begin_delay as *const () as usize as u64);
            }
            in_delay_slot = true;
        }
        cursor += 1;
    }

    // Straight-line fallthrough Direct RW Block-Linking hook (5 bytes total, zero dead PC/pc_phys stores)!
    if !broke_path_a && !in_delay_slot && delay_flag == 0 && !words.is_empty() {
        let last_w = words[words.len() - 1];
        let last_op = supported(last_w).unwrap();
        let is_cop1_branch = (last_w >> 26) == 17 && ((last_w >> 21) & 0x1F) == 8;
        if !last_op.is_branch() && !is_cop1_branch && last_w != 0x4200_0018 {
            let fallthrough = pc + (words.len() as u64) * 4;
            if let Some(ft_phys) = resolve_static_link_phys(pc, phys_address, fallthrough) {
                code.extend_from_slice(&[0xE9, 0, 0, 0, 0]);
                out_link_reqs[0] = Some((fallthrough, ft_phys, final_retired, code.len() - 4));
                link_return_pos[0] = code.len();
            }
        }
    }

    // Hot-path normal return + epilogue.
    let normal_ret = final_retired | delay_flag;
    code.push(0xB8); // mov eax, normal_ret
    code.extend_from_slice(&normal_ret.to_le_bytes());
    let epilogue = code.len();
    // Record THIS exiting block's PC and physical base into `BlockExitMeta` (`r15`)!
    code.extend_from_slice(&[0x48, 0xB9]); // mov rcx, pc
    code.extend_from_slice(&pc.to_le_bytes());
    code.extend_from_slice(&[0x49, 0x89, 0x0F]); // mov [r15], rcx
    code.extend_from_slice(&[0x48, 0xB9]); // mov rcx, phys_address
    code.extend_from_slice(&phys_address.to_le_bytes());
    code.extend_from_slice(&[0x49, 0x89, 0x4F, 0x08]); // mov [r15 + 8], rcx

    let epilogue_common = code.len();
    // Pack self-loop + linked extra retired count into upper 32 bits of rax.
    code.extend_from_slice(&[
        0x48, 0xC1, 0xE3, 0x20, // shl rbx, 32
        0x48, 0x09, 0xD8, // or rax, rbx
    ]);
    emit_spill_r13(code, &off);
    code.extend_from_slice(&[
        0x48, 0x83, 0xC4, 0x20, // add rsp, 32
        0x5B, // pop rbx
        0x41, 0x5F, // pop r15
        0x41, 0x5E, // pop r14
        0x41, 0x5D, // pop r13
        0x41, 0x5C, // pop r12
        0xC3, // ret
    ]);

    // Out-of-line cold stubs.
    let cold_start = code.len();
    epilogue_jumps.reserve(cold_stubs.len() * 2);
    for stub in cold_stubs {
        match stub {
            ColdStub::EventTo { jcc_patch, exit_pos } => {
                emit_event_tick(code, jcc_patch);
                code.extend_from_slice(&[0xE9, 0, 0, 0, 0]);
                let exit = code.len() - 4;
                patch_rel32(code, exit, exit_pos);
            }
            ColdStub::Event { jcc_patch, ret_val } => {
                emit_event_tick(code, jcc_patch);
                code.push(0xB8);
                code.extend_from_slice(&ret_val.to_le_bytes());
                emit_jmp(code, &mut epilogue_jumps);
            }
            ColdStub::HelperFaultOrDiscard { jcc_patch, retired } => {
                let pos = code.len();
                patch_rel32(code, jcc_patch, pos);
                code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                let ret_val = retired | FLAG_STOP_CHAIN;
                code.push(0xB8);
                code.extend_from_slice(&ret_val.to_le_bytes());
                emit_jmp(code, &mut epilogue_jumps);
            }
            ColdStub::StoreAbort { jcc_patch, retired } => {
                let pos = code.len();
                patch_rel32(code, jcc_patch, pos);
                emit_store_abort_body(code, retired, &mut epilogue_jumps);
            }
            ColdStub::SlowAluRun {
                jcc_patch,
                start_idx,
                len,
                resume_pos,
            } => {
                let pos = code.len();
                patch_rel32(code, jcc_patch, pos);
                let mut no_cache = RunRegCache::empty();
                let mut run_ev_patches = Vec::with_capacity(len);
                for offset_in_run in 0..len {
                    let idx = start_idx + offset_in_run;
                    let w = words[idx];
                    let sub_op = supported(w).unwrap();
                    emit_inline_op(code, sub_op, w, &off, &mut no_cache);
                    code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                    code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
                    let p = emit_ja_placeholder(code);
                    run_ev_patches.push((p, (idx + 1) as u32));
                }
                code.push(0xE9);
                let resume_jmp = code.len();
                code.extend_from_slice(&0u32.to_le_bytes());
                patch_rel32(code, resume_jmp, resume_pos);

                for (p, ret_val) in run_ev_patches {
                    emit_event_tick(code, p);
                    code.push(0xB8);
                    code.extend_from_slice(&ret_val.to_le_bytes());
                    emit_jmp(code, &mut epilogue_jumps);
                }
            }
            ColdStub::SlowMem {
                jcc_patches,
                is_store,
                index,
                opcode,
                resume_pos,
            } => {
                let pos = code.len();
                for p in jcc_patches.into_iter().flatten() {
                    patch_rel32(code, p, pos);
                }
                let retired = (index + 1) as u32;
                let instruction_pc = pc + index as u64 * 4;
                let instruction_phys = phys_address + index as u64 * 4;

                emit_spill_r13(code, &off);
                emit_store_pc(code, &off, instruction_pc, instruction_phys);
                let helper = if is_store {
                    block_store as *const () as usize as u64
                } else {
                    block_load as *const () as usize as u64
                };
                emit_call_arg(code, helper, opcode);
                if !is_store && ((opcode >> 16) & 0x1F) == 0 && (opcode >> 26) != 49 {
                    emit_clear_gpr0(code, off.gpr);
                }
                emit_load_r13_r14(code, &off);

                code.extend_from_slice(&[0x84, 0xC0]); // test al, al
                let abort_patch = emit_jnz_placeholder(code);

                code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
                let ev_patch = emit_ja_placeholder(code);

                code.push(0xE9);
                let resume_jmp = code.len();
                code.extend_from_slice(&0u32.to_le_bytes());
                patch_rel32(code, resume_jmp, resume_pos);

                // Event exit for slow mem
                emit_event_tick(code, ev_patch);
                code.push(0xB8);
                code.extend_from_slice(&retired.to_le_bytes());
                emit_jmp(code, &mut epilogue_jumps);

                // Fault / savestate exit for slow mem
                let abort_pos = code.len();
                patch_rel32(code, abort_patch, abort_pos);
                if is_store {
                    emit_store_abort_body(code, retired, &mut epilogue_jumps);
                } else {
                    code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                    let exc_val = retired | FLAG_STOP_CHAIN;
                    code.push(0xB8);
                    code.extend_from_slice(&exc_val.to_le_bytes());
                    emit_jmp(code, &mut epilogue_jumps);
                }
            }
            ColdStub::SlowCop1 {
                jcc_patch,
                index,
                opcode,
                resume_pos,
            } => {
                let pos = code.len();
                patch_rel32(code, jcc_patch, pos);
                let retired = (index + 1) as u32;
                let instruction_pc = pc + index as u64 * 4;
                let instruction_phys = phys_address + index as u64 * 4;

                emit_spill_r13(code, &off);
                emit_store_pc(code, &off, instruction_pc, instruction_phys);
                emit_call_arg(code, block_cop1 as *const () as usize as u64, opcode);
                if helper_writes_gpr0(BlockOp::Cop1, opcode) {
                    emit_clear_gpr0(code, off.gpr);
                }
                emit_load_r13_r14(code, &off);

                code.extend_from_slice(&[0x84, 0xC0]); // test al, al
                let abort_patch = emit_jnz_placeholder(code);

                code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
                let ev_patch = emit_ja_placeholder(code);

                code.push(0xE9);
                let resume_jmp = code.len();
                code.extend_from_slice(&0u32.to_le_bytes());
                patch_rel32(code, resume_jmp, resume_pos);

                emit_event_tick(code, ev_patch);
                code.push(0xB8);
                code.extend_from_slice(&retired.to_le_bytes());
                emit_jmp(code, &mut epilogue_jumps);

                let abort_pos = code.len();
                patch_rel32(code, abort_patch, abort_pos);
                code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                let exc_val = retired | FLAG_STOP_CHAIN;
                code.push(0xB8);
                code.extend_from_slice(&exc_val.to_le_bytes());
                emit_jmp(code, &mut epilogue_jumps);
            }
            ColdStub::SlowCop0 {
                jcc_patches,
                index,
                opcode,
                resume_pos,
            } => {
                let pos = code.len();
                for p in jcc_patches {
                    patch_rel32(code, p, pos);
                }
                let retired = (index + 1) as u32;
                let instruction_pc = pc + index as u64 * 4;
                let instruction_phys = phys_address + index as u64 * 4;

                emit_spill_r13(code, &off);
                emit_store_pc(code, &off, instruction_pc, instruction_phys);
                emit_call_arg(code, block_cop0 as *const () as usize as u64, opcode);
                emit_load_r13_r14(code, &off);

                code.extend_from_slice(&[0x84, 0xC0]); // test al, al
                let abort_patch = emit_jnz_placeholder(code);

                code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                code.extend_from_slice(&[0x4D, 0x39, 0xF5]); // cmp r13, r14
                let ev_patch = emit_ja_placeholder(code);

                code.push(0xE9);
                let resume_jmp = code.len();
                code.extend_from_slice(&0u32.to_le_bytes());
                patch_rel32(code, resume_jmp, resume_pos);

                emit_event_tick(code, ev_patch);
                code.push(0xB8);
                code.extend_from_slice(&retired.to_le_bytes());
                emit_jmp(code, &mut epilogue_jumps);

                let abort_pos = code.len();
                patch_rel32(code, abort_patch, abort_pos);
                code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
                let exc_val = retired | FLAG_STOP_CHAIN;
                code.push(0xB8);
                code.extend_from_slice(&exc_val.to_le_bytes());
                emit_jmp(code, &mut epilogue_jumps);
            }
            ColdStub::InlineBranchEvent {
                jcc_patch,
                misaligned,
                delay_misses,
                branch_pc,
                kind,
                retired,
            } => {
                emit_event_tick(code, jcc_patch);
                code.extend_from_slice(&[0xE9, 0, 0, 0, 0]);
                let to_event = code.len() - 4;
                let pos = code.len();
                for miss in delay_misses.into_iter().flatten() {
                    patch_rel32(code, miss, pos);
                }
                if delay_misses.iter().any(Option::is_some) {
                    emit_restore_branch(code, kind);
                }
                // An exit before the slot already has the condition in r8 or the target in r9.
                let event_pos = code.len();
                patch_rel32(code, to_event, event_pos);
                if let Some(p) = misaligned {
                    patch_rel32(code, p, event_pos);
                }
                emit_spill_r13(code, &off);
                // Prepare Win64 args: rcx=r12(Device*), rdx=branch_pc, r8=target, r9d=taken.
                match kind {
                    InlineBranchTarget::Conditional { target } => {
                        // Copy r8b -> r9d BEFORE loading target into r8!
                        code.extend_from_slice(&[0x45, 0x0F, 0xB6, 0xC8]); // movzx r9d, r8b
                        code.extend_from_slice(&[0x49, 0xB8]); // mov r8, target
                        code.extend_from_slice(&target.to_le_bytes());
                    }
                    InlineBranchTarget::RegInR9 => {
                        // Copy r9 -> r8 BEFORE setting r9d = 1!
                        code.extend_from_slice(&[0x4D, 0x89, 0xC8]); // mov r8, r9
                        code.extend_from_slice(&[0x41, 0xB9, 1, 0, 0, 0]); // mov r9d, 1
                    }
                    InlineBranchTarget::Static(target) => {
                        code.extend_from_slice(&[0x49, 0xB8]); // mov r8, target
                        code.extend_from_slice(&target.to_le_bytes());
                        code.extend_from_slice(&[0x41, 0xB9, 1, 0, 0, 0]); // mov r9d, 1
                    }
                }
                code.extend_from_slice(&[0x48, 0xBA]); // mov rdx, branch_pc
                code.extend_from_slice(&branch_pc.to_le_bytes());
                code.extend_from_slice(&[0x4C, 0x89, 0xE1]); // mov rcx, r12
                let fn_addr = cold_materialize_branch as *const () as usize as u64;
                code.extend_from_slice(&[0x48, 0xB8]);
                code.extend_from_slice(&fn_addr.to_le_bytes());
                code.extend_from_slice(&[0xFF, 0xD0]); // call rax
                emit_load_r13_r14(code, &off);

                code.push(0xB8);
                code.extend_from_slice(&retired.to_le_bytes());
                emit_jmp(code, &mut epilogue_jumps);
            }
        }
    }

    for jmp_patch in epilogue_jumps {
        patch_rel32(code, jmp_patch, epilogue);
    }

    if !bail_jumps.is_empty() {
        let bail_pos = code.len();
        for p in bail_jumps {
            patch_rel32(code, p, bail_pos);
        }
        // Commit THIS block's own start PC into `device.cpu.pc` so predecessor never needed to store PC!
        code.extend_from_slice(&[0x48, 0xB8]);
        code.extend_from_slice(&pc.to_le_bytes());
        code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]);
        emit_disp32(code, off.pc);
        let bail_val = FLAG_PC_DIRECT | FLAG_LINK_BAIL;
        code.push(0xB8);
        code.extend_from_slice(&bail_val.to_le_bytes());
        code.push(0xE9);
        let j_pos = code.len();
        code.extend_from_slice(&0u32.to_le_bytes());
        patch_rel32(code, j_pos, epilogue_common);
    }

    let cold = cold_start..code.len();

    let mut links: [Option<RawLinkOut>; 2] = [None, None];
    for (slot_idx, req) in out_link_reqs.into_iter().enumerate() {
        if let Some((target_pc, target_phys, ret_cnt, hot_disp_off)) = req {
            let tramp_off = code.len();
            // cmp ebx, 65536; jae link_return_pos[slot_idx]
            code.extend_from_slice(&[0x81, 0xFB, 0x00, 0x00, 0x01, 0x00]);
            code.extend_from_slice(&[0x0F, 0x83]);
            let jae_pos = code.len();
            code.extend_from_slice(&0u32.to_le_bytes());
            patch_rel32(code, jae_pos, link_return_pos[slot_idx]);
            // add ebx, ret_cnt
            code.extend_from_slice(&[0x81, 0xC3]);
            code.extend_from_slice(&ret_cnt.to_le_bytes());
            // Patchable `jmp rel32` to target block's `same_line_entry` or `cross_line_entry`!
            code.extend_from_slice(&[0xE9, 0, 0, 0, 0]);
            let tramp_disp_off = code.len() - 4;
            links[slot_idx] = Some(RawLinkOut {
                target_pc,
                target_phys,
                hot_disp_off,
                tramp_off,
                tramp_disp_off,
            });
        }
    }

    EmittedBlockInfo {
        rust_entry_off,
        cross_line_entry_off,
        same_line_entry_off,
        links,
        cold,
    }
}

fn emit_inline_branch_eval(
    code: &mut Vec<u8>,
    op: BlockOp,
    opcode: u32,
    branch_pc: u64,
    delay_word: u32,
    off: &Offsets,
) -> InlineBranchTarget {
    let rs = ((opcode >> 21) & 0x1F) as usize;
    let rt = ((opcode >> 16) & 0x1F) as usize;
    let rd = ((opcode >> 11) & 0x1F) as usize;
    let imm_i16 = opcode as u16 as i16;

    match op {
        BlockOp::PrimaryBranch if matches!(opcode >> 26, 2 | 3) => {
            let target =
                ((branch_pc + 4) & 0xFFFF_FFFF_F000_0000) | (((opcode & 0x03FF_FFFF) as u64) << 2);
            if (opcode >> 26) == 3 {
                emit_store_link(code, 31, branch_pc + 8, off.gpr);
            }
            if target == branch_pc && delay_word == 0 {
                code.extend_from_slice(&[0x4D, 0x89, 0xF5]); // mov r13, r14 (idle loop skip)
            }
            InlineBranchTarget::Static(target)
        }
        BlockOp::Jr | BlockOp::Jalr => {
            // Read target from gpr[rs] into r9 BEFORE jalr writes link to gpr[rd].
            if rs == 0 {
                code.extend_from_slice(&[0x45, 0x31, 0xC9]); // xor r9d, r9d
            } else {
                code.extend_from_slice(&[0x4D, 0x8B, 0x8C, 0x24]); // mov r9, [r12 + gpr + rs*8]
                emit_disp32(code, off.gpr + rs * 8);
            }
            if op == BlockOp::Jalr && rd != 0 {
                emit_store_link(code, rd, branch_pc + 8, off.gpr);
            }
            InlineBranchTarget::RegInR9
        }
        _ => {
            let target = branch_pc
                .wrapping_add((imm_i16 as i64 as u64) << 2)
                .wrapping_add(4);
            emit_load_gpr64_mem(code, rs, off.gpr);
            let pri = opcode >> 26;
            if matches!(pri, 4 | 5) {
                if rt == 0 {
                    code.extend_from_slice(&[0x48, 0x85, 0xC0]); // test rax, rax
                } else {
                    code.extend_from_slice(&[0x49, 0x3B, 0x84, 0x24]); // cmp rax, [r12 + rt*8]
                    emit_disp32(code, off.gpr + rt * 8);
                }
                let setcc = if pri == 4 { 0x94 } else { 0x95 }; // sete / setne
                code.extend_from_slice(&[0x0F, setcc, 0xC0]);
            } else {
                code.extend_from_slice(&[0x48, 0x85, 0xC0]); // test rax, rax
                let setcc = match (pri, (opcode >> 16) & 0x1F) {
                    (6, _) => 0x9E,      // blez: setle
                    (7, _) => 0x9F,      // bgtz: setg
                    (1, 0 | 16) => 0x9C, // bltz / bltzal: setl
                    (1, 1 | 17) => 0x9D, // bgez / bgezal: setge
                    _ => unreachable!(),
                };
                code.extend_from_slice(&[0x0F, setcc, 0xC0]);
            }
            code.extend_from_slice(&[0x41, 0x88, 0xC0]); // mov r8b, al

            if pri == 1 && matches!((opcode >> 16) & 0x1F, 16 | 17) {
                emit_store_link(code, 31, branch_pc + 8, off.gpr);
            }
            if imm_i16 == -1 && delay_word == 0 {
                code.extend_from_slice(&[
                    0x45, 0x84, 0xC0, // test r8b, r8b
                    0x4D, 0x0F, 0x45, 0xEE, // cmovne r13, r14 (idle loop skip when taken)
                ]);
            }
            InlineBranchTarget::Conditional { target }
        }
    }
}

fn emit_store_link(code: &mut Vec<u8>, reg: usize, link_pc: u64, gpr_offset: usize) {
    code.extend_from_slice(&[0x48, 0xB8]); // mov rax, link_pc
    code.extend_from_slice(&link_pc.to_le_bytes());
    code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]); // mov [r12 + gpr + reg*8], rax
    emit_disp32(code, gpr_offset + reg * 8);
}

fn emit_inline_dcache_mem(code: &mut Vec<u8>, opcode: u32, off: &Offsets) -> [Option<usize>; 8] {
    let pri = opcode >> 26;
    let rs = ((opcode >> 21) & 0x1F) as usize;
    let rt = ((opcode >> 16) & 0x1F) as usize;
    let imm_se32 = (opcode as u16 as i16) as i32;

    let patch_cu1 = if matches!(pri, 49 | 57) {
        code.extend_from_slice(&[0x41, 0xF7, 0x84, 0x24]); // test dword ptr [r12 + status], CU1
        emit_disp32(code, off.status);
        code.extend_from_slice(&0x2000_0000u32.to_le_bytes());
        Some(emit_je_placeholder(code))
    } else {
        None
    };

    // 1. Virtual address in rax = gpr[rs] + se16(imm).
    emit_load_gpr64_mem(code, rs, off.gpr);
    if imm_se32 != 0 {
        code.extend_from_slice(&[0x48, 0x05]); // add rax, imm_se32
        code.extend_from_slice(&imm_se32.to_le_bytes());
    }

    // 2. Natural alignment, then cached KSEG0 or a cached TLB-mapped page (KUSEG/KSEG2/3).
    let low_mask: u32 = match pri {
        32 | 36 | 40 => 0,
        33 | 37 | 41 => 1,
        55 | 63 => 7,
        _ => 3,
    };
    let patch_align = if low_mask != 0 {
        code.push(0xA9); // test eax, low_mask
        code.extend_from_slice(&low_mask.to_le_bytes());
        Some(emit_jnz_placeholder(code))
    } else {
        None
    };
    code.extend_from_slice(&[0x49, 0x89, 0xC1]); // mov r9, rax (virtual address)
    code.extend_from_slice(&[0x89, 0xC1, 0x81, 0xE1, 0x00, 0x00, 0x00, 0xE0]); // mov ecx, eax; and ecx, 0xE000_0000
    code.extend_from_slice(&[0x81, 0xF9, 0x00, 0x00, 0x00, 0x80]); // cmp ecx, 0x8000_0000
    code.extend_from_slice(&[0x0F, 0x84]); // je kseg0
    let je_kseg0 = code.len();
    code.extend_from_slice(&[0; 4]);
    code.extend_from_slice(&[0x81, 0xF9, 0x00, 0x00, 0x00, 0xA0]); // cmp ecx, 0xA000_0000
    let patch_kseg1 = emit_je_placeholder(code);
    // Sign-extended 32-bit address only (memory::translate_address's 0x9000... hack stays slow).
    code.extend_from_slice(&[0x48, 0x63, 0xC8, 0x48, 0x39, 0xC1]); // movsxd rcx, eax; cmp rcx, rax
    let patch_ext = emit_jnz_placeholder(code);
    // Flat page table (tlb_flat.rs): entry = phys_page | 1 for cached mapped pages, 0 = slow path.
    let flat_disp: u32 = if matches!(pri, 40 | 41 | 43 | 57 | 63) {
        (super::tlb_flat::PAGES * 4) as u32
    } else {
        0
    };
    code.extend_from_slice(&[0x4D, 0x8B, 0x84, 0x24]); // mov r8, [r12 + tlb_flat.base]
    emit_disp32(code, off.tlb_flat);
    code.extend_from_slice(&[0x4D, 0x85, 0xC0]); // test r8, r8
    let patch_tlb_tag = emit_je_placeholder(code);
    code.extend_from_slice(&[
        0x89, 0xC1, 0xC1, 0xE9, 0x0C, // mov ecx, eax; shr ecx, 12 (page)
        0x41, 0x8B, 0x8C, 0x88, // mov ecx, [r8 + rcx*4 + flat_disp]
    ]);
    code.extend_from_slice(&flat_disp.to_le_bytes());
    code.extend_from_slice(&[0x85, 0xC9]); // test ecx, ecx
    let patch_tlb_uncached = emit_je_placeholder(code);
    code.extend_from_slice(&[
        0x81, 0xE1, 0x00, 0xF0, 0xFF, 0xFF, // and ecx, 0xFFFF_F000
        0x25, 0xFF, 0x0F, 0x00, 0x00, // and eax, 0xFFF
        0x09, 0xC8, // or eax, ecx
        0xEB, 0x05, // jmp have_phys
    ]);
    let kseg0 = code.len();
    code[je_kseg0..je_kseg0 + 4].copy_from_slice(&((kseg0 - je_kseg0 - 4) as i32).to_le_bytes());

    // 3. phys in eax; rdx = &device.memory.dcache[((virt >> 4) & 0x1FF)] (virtually indexed).
    code.extend_from_slice(&[
        0x25, 0xFF, 0xFF, 0xFF, 0x1F, // and eax, 0x1FFF_FFFF
        0x44, 0x89, 0xC9, // have_phys: mov ecx, r9d
        0xC1, 0xE9, 0x04, // shr ecx, 4
        0x81, 0xE1, 0xFF, 0x01, 0x00, 0x00, // and ecx, 0x1FF
        0x69, 0xC9, // imul ecx, ecx, DCACHE_STRIDE
    ]);
    code.extend_from_slice(&(DCACHE_STRIDE as i32).to_le_bytes());
    code.extend_from_slice(&[0x49, 0x8D, 0x94, 0x0C]); // lea rdx, [r12 + rcx + dcache_offset]
    emit_disp32(code, off.dcache);

    // 4. Verify dcache_hit: valid != 0 && (tag & 0x1FFF_FFFC) == (phys & 0x1FFF_F000).
    code.extend_from_slice(&[0x80, 0xBA]); // cmp byte ptr [rdx + DC_VALID_OFF], 0
    emit_disp32(code, DC_VALID_OFF);
    code.push(0);
    let patch_valid = emit_je_placeholder(code);

    code.extend_from_slice(&[0x8B, 0x8A]); // mov ecx, [rdx + DC_TAG_OFF]
    emit_disp32(code, DC_TAG_OFF);
    code.extend_from_slice(&[
        0x81, 0xE1, 0xFC, 0xFF, 0xFF, 0x1F, // and ecx, 0x1FFF_FFFC
        0x41, 0x89, 0xC0, // mov r8d, eax
        0x41, 0x81, 0xE0, 0x00, 0xF0, 0xFF, 0x1F, // and r8d, 0x1FFF_F000
        0x44, 0x39, 0xC1, // cmp ecx, r8d
    ]);
    let patch_tag = emit_jnz_placeholder(code);

    // 5. DCache hit! Big-endian sub-word offset inside host little-endian [u32; 4].
    match pri {
        32 | 36 | 40 => code.extend_from_slice(&[0x83, 0xE0, 0x0F, 0x83, 0xF0, 0x03]), // (eax & 15) ^ 3
        33 | 37 | 41 => code.extend_from_slice(&[0x83, 0xE0, 0x0E, 0x83, 0xF0, 0x02]), // (eax & 14) ^ 2
        55 | 63 => code.extend_from_slice(&[0x83, 0xE0, 0x08]),                        // eax & 8
        _ => code.extend_from_slice(&[0x83, 0xE0, 0x0C]),                              // eax & 12
    }

    match pri {
        32 if rt != 0 => {
            code.extend_from_slice(&[0x48, 0x0F, 0xBE, 0x84, 0x02]); // movsx rax, byte ptr [rdx + rax + DC_WORDS_OFF]
            emit_disp32(code, DC_WORDS_OFF);
            emit_store_gpr_mem(code, rt, off.gpr);
        }
        36 if rt != 0 => {
            code.extend_from_slice(&[0x0F, 0xB6, 0x84, 0x02]); // movzx eax, byte ptr [rdx + rax + DC_WORDS_OFF]
            emit_disp32(code, DC_WORDS_OFF);
            emit_store_gpr_mem(code, rt, off.gpr);
        }
        33 if rt != 0 => {
            code.extend_from_slice(&[0x48, 0x0F, 0xBF, 0x84, 0x02]); // movsx rax, word ptr [rdx + rax + DC_WORDS_OFF]
            emit_disp32(code, DC_WORDS_OFF);
            emit_store_gpr_mem(code, rt, off.gpr);
        }
        37 if rt != 0 => {
            code.extend_from_slice(&[0x0F, 0xB7, 0x84, 0x02]); // movzx eax, word ptr [rdx + rax + DC_WORDS_OFF]
            emit_disp32(code, DC_WORDS_OFF);
            emit_store_gpr_mem(code, rt, off.gpr);
        }
        35 if rt != 0 => {
            code.extend_from_slice(&[0x48, 0x63, 0x84, 0x02]); // movsxd rax, dword ptr [rdx + rax + DC_WORDS_OFF]
            emit_disp32(code, DC_WORDS_OFF);
            emit_store_gpr_mem(code, rt, off.gpr);
        }
        39 if rt != 0 => {
            code.extend_from_slice(&[0x8B, 0x84, 0x02]); // mov eax, dword ptr [rdx + rax + DC_WORDS_OFF]
            emit_disp32(code, DC_WORDS_OFF);
            emit_store_gpr_mem(code, rt, off.gpr);
        }
        40 => {
            emit_load_rcx32_mem(code, rt, off.gpr);
            code.extend_from_slice(&[0x88, 0x8C, 0x02]); // mov [rdx + rax + DC_WORDS_OFF], cl
            emit_disp32(code, DC_WORDS_OFF);
            emit_mark_dcache_dirty(code);
        }
        41 => {
            emit_load_rcx32_mem(code, rt, off.gpr);
            code.extend_from_slice(&[0x66, 0x89, 0x8C, 0x02]); // mov [rdx + rax + DC_WORDS_OFF], cx
            emit_disp32(code, DC_WORDS_OFF);
            emit_mark_dcache_dirty(code);
        }
        43 => {
            emit_load_rcx32_mem(code, rt, off.gpr);
            code.extend_from_slice(&[0x89, 0x8C, 0x02]); // mov [rdx + rax + DC_WORDS_OFF], ecx
            emit_disp32(code, DC_WORDS_OFF);
            emit_mark_dcache_dirty(code);
        }
        55 if rt != 0 => {
            // ld: high word at the lower address, low word at +4.
            code.extend_from_slice(&[0x8B, 0x8C, 0x02]); // mov ecx, [rdx + rax + DC_WORDS_OFF]
            emit_disp32(code, DC_WORDS_OFF);
            code.extend_from_slice(&[0x8B, 0x84, 0x02]); // mov eax, [rdx + rax + DC_WORDS_OFF + 4]
            emit_disp32(code, DC_WORDS_OFF + 4);
            code.extend_from_slice(&[0x48, 0xC1, 0xE1, 0x20, 0x48, 0x09, 0xC8]); // shl rcx, 32; or rax, rcx
            emit_store_gpr_mem(code, rt, off.gpr);
        }
        63 => {
            if rt == 0 {
                code.extend_from_slice(&[0x31, 0xC9]); // xor ecx, ecx
            } else {
                code.extend_from_slice(&[0x49, 0x8B, 0x8C, 0x24]); // mov rcx, [r12 + gpr[rt]]
                emit_disp32(code, off.gpr + rt * 8);
            }
            code.extend_from_slice(&[0x89, 0x8C, 0x02]); // mov [rdx + rax + DC_WORDS_OFF + 4], ecx
            emit_disp32(code, DC_WORDS_OFF + 4);
            code.extend_from_slice(&[0x48, 0xC1, 0xE9, 0x20]); // shr rcx, 32
            code.extend_from_slice(&[0x89, 0x8C, 0x02]); // mov [rdx + rax + DC_WORDS_OFF], ecx
            emit_disp32(code, DC_WORDS_OFF);
            emit_mark_dcache_dirty(code);
        }
        49 => {
            code.extend_from_slice(&[0x8B, 0x84, 0x02]); // mov eax, [rdx + rax + DC_WORDS_OFF]
            emit_disp32(code, DC_WORDS_OFF);
            emit_store_fpr_single_eax(code, rt, false, off);
        }
        57 => {
            code.push(0xB9); // mov ecx, FR=0 word address of ft
            code.extend_from_slice(&(fpr_word_fr0(off, rt) as u32).to_le_bytes());
            code.extend_from_slice(&[0x41, 0xB8]); // mov r8d, FR=1 word address of ft
            code.extend_from_slice(&((off.fgr + rt * 8) as u32).to_le_bytes());
            code.extend_from_slice(&[0x41, 0xF7, 0x84, 0x24]); // test [r12 + status], FR
            emit_disp32(code, off.status);
            code.extend_from_slice(&0x0400_0000u32.to_le_bytes());
            code.extend_from_slice(&[
                0x41, 0x0F, 0x45, 0xC8, // cmovne ecx, r8d
                0x41, 0x8B, 0x0C, 0x0C, // mov ecx, [r12 + rcx]
                0x89, 0x8C, 0x02, // mov [rdx + rax + DC_WORDS_OFF], ecx
            ]);
            emit_disp32(code, DC_WORDS_OFF);
            emit_mark_dcache_dirty(code);
        }
        _ => {} // Load with rt == 0: dcache checked & +2 cycles charged, gpr[0] untouched.
    }

    [
        patch_cu1,
        patch_align,
        Some(patch_kseg1),
        Some(patch_ext),
        Some(patch_tlb_tag),
        Some(patch_tlb_uncached),
        Some(patch_valid),
        Some(patch_tag),
    ]
}

fn emit_mark_dcache_dirty(code: &mut Vec<u8>) {
    code.extend_from_slice(&[0xC6, 0x82]); // mov byte ptr [rdx + DC_DIRTY_OFF], 1
    emit_disp32(code, DC_DIRTY_OFF);
    code.push(1);
}

fn emit_inline_mfc0(code: &mut Vec<u8>, opcode: u32, off: &Offsets) -> bool {
    let rs = (opcode >> 21) & 0x1F;
    let rt = ((opcode >> 16) & 0x1F) as usize;
    let rd = ((opcode >> 11) & 0x1F) as usize;
    if !matches!(rs, 0 | 1) || rd == 1 {
        return false;
    }
    if rt == 0 {
        return true;
    }
    if rd == device::cop0::COP0_COUNT_REG {
        code.extend_from_slice(&[
            0x4C, 0x89, 0xE8, // mov rax, r13
            0x48, 0xD1, 0xE8, // shr rax, 1
        ]);
        if rs == 0 {
            code.extend_from_slice(&[0x48, 0x63, 0xC0]); // movsxd rax, eax
        }
    } else {
        let src_off = if matches!(rd, 7 | 21..=25 | 31) {
            off.cop0_latch
        } else {
            off.cop0_regs + rd * 8
        };
        if rs == 0 {
            code.extend_from_slice(&[0x49, 0x63, 0x84, 0x24]); // movsxd rax, dword ptr [r12 + src_off]
        } else {
            code.extend_from_slice(&[0x49, 0x8B, 0x84, 0x24]); // mov rax, [r12 + src_off]
        }
        emit_disp32(code, src_off);
    }
    emit_store_gpr_mem(code, rt, off.gpr);
    true
}

fn emit_inline_mtc0_status(code: &mut Vec<u8>, opcode: u32, off: &Offsets) -> Option<[usize; 3]> {
    let rs = (opcode >> 21) & 0x1F;
    let rt = ((opcode >> 16) & 0x1F) as usize;
    let rd = ((opcode >> 11) & 0x1F) as usize;
    if rs != 4 || rd != device::cop0::COP0_STATUS_REG {
        return None;
    }

    // rax = se32(gpr[rt] as u32)
    if rt == 0 {
        code.extend_from_slice(&[0x31, 0xC0]);
    } else {
        code.extend_from_slice(&[0x49, 0x63, 0x84, 0x24]); // movsxd rax, dword ptr [r12 + gpr + rt*8]
        emit_disp32(code, off.gpr + rt * 8);
    }
    // Check if FR bit changed: ((eax ^ old_status) & 0x0400_0000) != 0 -> slow_cop0
    code.extend_from_slice(&[0x41, 0x8B, 0x8C, 0x24]); // mov ecx, [r12 + status]
    emit_disp32(code, off.status);
    code.extend_from_slice(&[
        0x89, 0xC2, // mov edx, eax
        0x31, 0xCA, // xor edx, ecx
        0xF7, 0xC2, 0x00, 0x00, 0x00, 0x04, // test edx, 0x0400_0000
    ]);
    let p_fr = emit_jnz_placeholder(code);

    // Compute new Status in rax (keep reg_latch write after checks or idempotent).
    code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]); // mov [r12 + cop0_latch], rax
    emit_disp32(code, off.cop0_latch);
    code.extend_from_slice(&[0x25, 0xFF, 0xFF, 0x57, 0xFF]); // and eax, 0xFF57_FFFF
    code.extend_from_slice(&[0x48, 0xB9]); // mov rcx, !0xFF57_FFFFu64
    code.extend_from_slice(&(!0xFF57_FFFFu64).to_le_bytes());
    code.extend_from_slice(&[0x49, 0x23, 0x8C, 0x24]); // and rcx, [r12 + status]
    emit_disp32(code, off.status);
    code.extend_from_slice(&[0x48, 0x09, 0xC8]); // or rax, rcx (rax = new Status)

    // Fast interrupt-free check: if (eax & 7) != 1, interrupts are masked -> store & done!
    code.extend_from_slice(&[
        0x89, 0xC2, // mov edx, eax
        0x83, 0xE2, 0x07, // and edx, 7
        0x83, 0xFA, 0x01, // cmp edx, 1
        0x75, 0x00, // jne commit_status
    ]);
    let jne_disp = code.len() - 1;
    // (eax & 7) == 1: verify (mi_intr & mi_mask) == 0 && (eax & cause & 0xFF00) == 0.
    code.extend_from_slice(&[0x41, 0x8B, 0x8C, 0x24]); // mov ecx, [r12 + mi_intr]
    emit_disp32(code, off.mi_intr);
    code.extend_from_slice(&[0x41, 0x23, 0x8C, 0x24]); // and ecx, [r12 + mi_mask]
    emit_disp32(code, off.mi_mask);
    let p_mi = emit_jnz_placeholder(code);
    code.extend_from_slice(&[0x41, 0x8B, 0x8C, 0x24]); // mov ecx, [r12 + cause]
    emit_disp32(code, off.cause);
    code.extend_from_slice(&[
        0x21, 0xC1, // and ecx, eax
        0xF7, 0xC1, 0x00, 0xFF, 0x00, 0x00, // test ecx, 0xFF00
    ]);
    let p_ip = emit_jnz_placeholder(code);

    let commit_pos = code.len();
    code[jne_disp] = u8::try_from(commit_pos - (jne_disp + 1)).unwrap();
    code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]); // mov [r12 + status], rax
    emit_disp32(code, off.status);
    Some([p_fr, p_mi, p_ip])
}

fn emit_inline_cop1(code: &mut Vec<u8>, opcode: u32, off: &Offsets) -> Option<(usize, u8)> {
    let fmt = (opcode >> 21) & 0x1F;
    let ft = ((opcode >> 16) & 0x1F) as usize;
    let fs = ((opcode >> 11) & 0x1F) as usize;
    let fd = ((opcode >> 6) & 0x1F) as usize;
    let funct = opcode & 0x3F;

    if !matches!((fmt, funct), (0, _) | (4, _) | (16, 0..=7)) {
        return None;
    }

    // Guard COP0_STATUS_CU1 != 0 -> cold_cop1 if unusable.
    code.extend_from_slice(&[0x41, 0xF7, 0x84, 0x24]);
    emit_disp32(code, off.status);
    code.extend_from_slice(&0x2000_0000u32.to_le_bytes());
    let cu1_patch = emit_je_placeholder(code);

    let total_cycles: u8 = match fmt {
        0 => {
            // mfc1 rt, fs
            if ft != 0 {
                emit_load_fpr_word_eax(code, fs, off);
                code.extend_from_slice(&[0x48, 0x63, 0xC0]); // movsxd rax, eax
                emit_store_gpr_mem(code, ft, off.gpr);
            }
            1
        }
        4 => {
            // mtc1 rt, fs
            emit_load_gpr32_mem(code, ft, off.gpr);
            emit_store_fpr_single_eax(code, fs, false, off);
            1
        }
        16 => match funct {
            0..=3 => {
                // add.s (0), sub.s (1), mul.s (2), div.s (3)
                emit_load_fpr_single_eax(code, fs, off);
                code.extend_from_slice(&[0x66, 0x0F, 0x6E, 0xC0]); // movd xmm0, eax
                emit_load_fpr_ft_eax(code, ft, off);
                code.extend_from_slice(&[0x66, 0x0F, 0x6E, 0xC8]); // movd xmm1, eax
                let sse_op = match funct {
                    0 => 0x58, // addss
                    1 => 0x5C, // subss
                    2 => 0x59, // mulss
                    _ => 0x5E, // divss
                };
                code.extend_from_slice(&[0xF3, 0x0F, sse_op, 0xC1, 0x66, 0x0F, 0x7E, 0xC0]); // op xmm0, xmm1; movd eax, xmm0
                emit_store_fpr_single_eax(code, fd, true, off);
                match funct {
                    0 | 1 => 3,
                    2 => 5,
                    _ => 29,
                }
            }
            4 => {
                // sqrt.s
                emit_load_fpr_single_eax(code, fs, off);
                code.extend_from_slice(&[
                    0x66, 0x0F, 0x6E, 0xC0, // movd xmm0, eax
                    0xF3, 0x0F, 0x51, 0xC0, // sqrtss xmm0, xmm0
                    0x66, 0x0F, 0x7E, 0xC0, // movd eax, xmm0
                ]);
                emit_store_fpr_single_eax(code, fd, true, off);
                29
            }
            5 => {
                // abs.s
                emit_load_fpr_single_eax(code, fs, off);
                code.extend_from_slice(&[0x25, 0xFF, 0xFF, 0xFF, 0x7F]); // and eax, 0x7FFF_FFFF
                emit_store_fpr_single_eax(code, fd, true, off);
                3
            }
            6 => {
                // mov.s: fgr[fd] = fgr[fs_index(fs)] (64-bit copy, matching fpu_instructions::mov_s)
                code.push(0xB9); // mov ecx, fgr + (fs & !1)*8
                code.extend_from_slice(&((off.fgr + (fs & !1) * 8) as u32).to_le_bytes());
                code.push(0xBA); // mov edx, fgr + fs*8
                code.extend_from_slice(&((off.fgr + fs * 8) as u32).to_le_bytes());
                code.extend_from_slice(&[0x41, 0xB8]); // mov r8d, fgr + fd*8
                code.extend_from_slice(&((off.fgr + fd * 8) as u32).to_le_bytes());
                code.extend_from_slice(&[0x41, 0xB9]); // mov r9d, fgr + fd*8
                code.extend_from_slice(&((off.fgr + fd * 8) as u32).to_le_bytes());
                code.extend_from_slice(&[0x41, 0xF7, 0x84, 0x24]); // test [r12 + status], FR
                emit_disp32(code, off.status);
                code.extend_from_slice(&0x0400_0000u32.to_le_bytes());
                code.extend_from_slice(&[
                    0x0F, 0x45, 0xCA, // cmovne ecx, edx
                    0x45, 0x0F, 0x45, 0xC1, // cmovne r8d, r9d
                    0x49, 0x8B, 0x04, 0x0C, // mov rax, [r12 + rcx]
                    0x4B, 0x89, 0x04, 0x04, // mov [r12 + r8], rax
                ]);
                1
            }
            7 => {
                // neg.s
                emit_load_fpr_single_eax(code, fs, off);
                code.extend_from_slice(&[0x35, 0x00, 0x00, 0x00, 0x80]); // xor eax, 0x8000_0000
                emit_store_fpr_single_eax(code, fd, true, off);
                1
            }
            _ => unreachable!(),
        },
        _ => unreachable!(),
    };

    Some((cu1_patch, total_cycles))
}

// Byte offset of the 32-bit word that MFC1/MTC1/LWC1/SWC1 access when Status.FR = 0: odd
// indices address the upper half of the even register (cop1::get_fpr_word).
fn fpr_word_fr0(off: &Offsets, idx: usize) -> usize {
    off.fgr + (idx & !1) * 8 + (idx & 1) * 4
}

// MFC1/MTC1/LWC1/SWC1 word access (cop1::get_fpr_word).
fn emit_load_fpr_word_eax(code: &mut Vec<u8>, idx: usize, off: &Offsets) {
    emit_load_fpr_select_eax(code, fpr_word_fr0(off, idx), off.fgr + idx * 8, off);
}

// Arithmetic fs operand: FR = 0 ignores the lowest index bit (cop1::fs_index).
fn emit_load_fpr_single_eax(code: &mut Vec<u8>, idx: usize, off: &Offsets) {
    emit_load_fpr_select_eax(code, off.fgr + (idx & !1) * 8, off.fgr + idx * 8, off);
}

// Arithmetic ft operand: always the full index.
fn emit_load_fpr_ft_eax(code: &mut Vec<u8>, idx: usize, off: &Offsets) {
    code.extend_from_slice(&[0x41, 0x8B, 0x84, 0x24]); // mov eax, [r12 + fgr + idx*8]
    emit_disp32(code, off.fgr + idx * 8);
}

fn emit_load_fpr_select_eax(code: &mut Vec<u8>, fr0: usize, fr1: usize, off: &Offsets) {
    code.push(0xB9); // mov ecx, fr0
    code.extend_from_slice(&(fr0 as u32).to_le_bytes());
    code.push(0xBA); // mov edx, fr1
    code.extend_from_slice(&(fr1 as u32).to_le_bytes());
    code.extend_from_slice(&[0x41, 0xF7, 0x84, 0x24]); // test [r12 + status], FR
    emit_disp32(code, off.status);
    code.extend_from_slice(&0x0400_0000u32.to_le_bytes());
    code.extend_from_slice(&[
        0x0F, 0x45, 0xCA, // cmovne ecx, edx
        0x41, 0x8B, 0x04, 0x0C, // mov eax, [r12 + rcx]
    ]);
}

// clear_high = false: MTC1/LWC1 word write (cop1::set_fpr_word).
// clear_high = true: 32-bit fd result zero-extended into fgr[fd] (fpu set_fd).
fn emit_store_fpr_single_eax(code: &mut Vec<u8>, idx: usize, clear_high: bool, off: &Offsets) {
    if !clear_high {
        code.push(0xB9);
        code.extend_from_slice(&(fpr_word_fr0(off, idx) as u32).to_le_bytes());
        code.push(0xBA);
        code.extend_from_slice(&((off.fgr + idx * 8) as u32).to_le_bytes());
        code.extend_from_slice(&[0x41, 0xF7, 0x84, 0x24]);
        emit_disp32(code, off.status);
        code.extend_from_slice(&0x0400_0000u32.to_le_bytes());
        code.extend_from_slice(&[
            0x0F, 0x45, 0xCA, // cmovne ecx, edx
            0x41, 0x89, 0x04, 0x0C, // mov [r12 + rcx], eax
        ]);
    } else {
        // eax writes zero-extend rax, so the upper half is cleared.
        code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]); // mov qword ptr [r12 + fgr + idx*8], rax
        emit_disp32(code, off.fgr + idx * 8);
    }
}

fn emit_load_gpr32_mem(code: &mut Vec<u8>, register: usize, gpr_offset: usize) {
    if register == 0 {
        code.extend_from_slice(&[0x31, 0xC0]);
    } else {
        code.extend_from_slice(&[0x41, 0x8B, 0x84, 0x24]);
        emit_disp32(code, gpr_offset + register * 8);
    }
}

fn emit_inline_op(
    code: &mut Vec<u8>,
    op: BlockOp,
    opcode: u32,
    off: &Offsets,
    cache: &mut RunRegCache,
) {
    let rs = ((opcode >> 21) & 0x1F) as usize;
    let rt = ((opcode >> 16) & 0x1F) as usize;
    let rd = ((opcode >> 11) & 0x1F) as usize;
    let sa = ((opcode >> 6) & 0x1F) as u8;
    let imm_u16 = opcode as u16;
    let imm_se32 = (imm_u16 as i16) as i32;

    match op {
        BlockOp::Sync => {}
        BlockOp::Addiu => {
            if rt == 0 {
                return;
            }
            if rs == 0 {
                code.extend_from_slice(&[0x48, 0xC7, 0xC0]);
                code.extend_from_slice(&imm_se32.to_le_bytes());
            } else {
                emit_load_gpr32_se(code, rs, off.gpr, cache);
                if imm_se32 != 0 {
                    code.extend_from_slice(&[0x05]); // add eax, imm32
                    code.extend_from_slice(&imm_se32.to_le_bytes());
                    code.extend_from_slice(&[0x48, 0x63, 0xC0]); // movsxd rax, eax
                }
            }
            emit_store_gpr(code, rt, off.gpr, cache);
        }
        BlockOp::Daddiu => {
            if rt == 0 {
                return;
            }
            if rs == 0 {
                code.extend_from_slice(&[0x48, 0xC7, 0xC0]);
                code.extend_from_slice(&imm_se32.to_le_bytes());
            } else {
                emit_load_gpr64(code, rs, off.gpr, cache);
                if imm_se32 != 0 {
                    code.extend_from_slice(&[0x48, 0x05]);
                    code.extend_from_slice(&imm_se32.to_le_bytes());
                }
            }
            emit_store_gpr(code, rt, off.gpr, cache);
        }
        BlockOp::Andi => {
            if rt == 0 {
                return;
            }
            if rs == 0 || imm_u16 == 0 {
                code.extend_from_slice(&[0x31, 0xC0]);
            } else {
                emit_load_gpr32(code, rs, off.gpr, cache);
                code.push(0x25);
                code.extend_from_slice(&u32::from(imm_u16).to_le_bytes());
            }
            emit_store_gpr(code, rt, off.gpr, cache);
        }
        BlockOp::Ori | BlockOp::Xori => {
            if rt == 0 {
                return;
            }
            emit_load_gpr64(code, rs, off.gpr, cache);
            if imm_u16 != 0 {
                code.push(0xB9);
                code.extend_from_slice(&u32::from(imm_u16).to_le_bytes());
                code.extend_from_slice(if op == BlockOp::Ori {
                    &[0x48, 0x09, 0xC8]
                } else {
                    &[0x48, 0x31, 0xC8]
                });
            }
            emit_store_gpr(code, rt, off.gpr, cache);
        }
        BlockOp::Lui => {
            if rt == 0 {
                return;
            }
            code.extend_from_slice(&[0x48, 0xC7, 0xC0]);
            code.extend_from_slice(&((u32::from(imm_u16) << 16) as i32).to_le_bytes());
            emit_store_gpr(code, rt, off.gpr, cache);
        }
        BlockOp::Slti | BlockOp::Sltiu => {
            if rt == 0 {
                return;
            }
            emit_load_gpr64(code, rs, off.gpr, cache);
            code.extend_from_slice(&[0x48, 0x81, 0xF8]);
            code.extend_from_slice(&imm_se32.to_le_bytes());
            let setcc = if op == BlockOp::Slti { 0x9C } else { 0x92 };
            code.extend_from_slice(&[0x0F, setcc, 0xC0, 0x0F, 0xB6, 0xC0]);
            emit_store_gpr(code, rt, off.gpr, cache);
        }
        BlockOp::Sll | BlockOp::Srl => {
            if rd == 0 {
                return;
            }
            emit_load_gpr32(code, rt, off.gpr, cache);
            if sa != 0 {
                let subop = if op == BlockOp::Sll { 0xE0 } else { 0xE8 };
                code.extend_from_slice(&[0xC1, subop, sa]);
            }
            code.extend_from_slice(&[0x48, 0x63, 0xC0]);
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::Sra => {
            if rd == 0 {
                return;
            }
            emit_load_gpr64(code, rt, off.gpr, cache);
            if sa != 0 {
                code.extend_from_slice(&[0x48, 0xC1, 0xF8, sa]);
            }
            code.extend_from_slice(&[0x48, 0x63, 0xC0]);
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::Dsll
        | BlockOp::Dsrl
        | BlockOp::Dsra
        | BlockOp::Dsll32
        | BlockOp::Dsrl32
        | BlockOp::Dsra32 => {
            if rd == 0 {
                return;
            }
            emit_load_gpr64(code, rt, off.gpr, cache);
            let amount = match op {
                BlockOp::Dsll32 | BlockOp::Dsrl32 | BlockOp::Dsra32 => sa + 32,
                _ => sa,
            };
            if amount != 0 {
                let subop = match op {
                    BlockOp::Dsll | BlockOp::Dsll32 => 0xE0,
                    BlockOp::Dsrl | BlockOp::Dsrl32 => 0xE8,
                    _ => 0xF8,
                };
                code.extend_from_slice(&[0x48, 0xC1, subop, amount]);
            }
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::Sllv | BlockOp::Srlv => {
            if rd == 0 {
                return;
            }
            emit_load_gpr32(code, rt, off.gpr, cache);
            emit_load_rcx32(code, rs, off.gpr, cache);
            let subop = if op == BlockOp::Sllv { 0xE0 } else { 0xE8 };
            code.extend_from_slice(&[0xD3, subop, 0x48, 0x63, 0xC0]);
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::Srav => {
            if rd == 0 {
                return;
            }
            emit_load_gpr64(code, rt, off.gpr, cache);
            emit_load_rcx32(code, rs, off.gpr, cache);
            code.extend_from_slice(&[
                0x83, 0xE1, 0x1F, // and ecx, 31
                0x48, 0xD3, 0xF8, // sar rax, cl
                0x48, 0x63, 0xC0, // movsxd rax, eax
            ]);
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::Dsllv | BlockOp::Dsrlv | BlockOp::Dsrav => {
            if rd == 0 {
                return;
            }
            emit_load_gpr64(code, rt, off.gpr, cache);
            emit_load_rcx32(code, rs, off.gpr, cache);
            let subop = match op {
                BlockOp::Dsllv => 0xE0,
                BlockOp::Dsrlv => 0xE8,
                _ => 0xF8,
            };
            code.extend_from_slice(&[0x48, 0xD3, subop]);
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::Addu | BlockOp::Subu => {
            if rd == 0 {
                return;
            }
            emit_load_gpr32(code, rs, off.gpr, cache);
            if rt != 0 {
                let slot = cache.guest_to_slot[rt];
                if slot != u8::MAX {
                    emit_load_rcx32(code, rt, off.gpr, cache);
                    code.extend_from_slice(if op == BlockOp::Addu {
                        &[0x01, 0xC8] // add eax, ecx
                    } else {
                        &[0x29, 0xC8] // sub eax, ecx
                    });
                } else {
                    let alu = if op == BlockOp::Addu { 0x03 } else { 0x2B };
                    code.extend_from_slice(&[0x41, alu, 0x84, 0x24]);
                    emit_disp32(code, off.gpr + rt * 8);
                }
            }
            code.extend_from_slice(&[0x48, 0x63, 0xC0]);
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::Daddu | BlockOp::Dsubu => {
            if rd == 0 {
                return;
            }
            emit_load_gpr64(code, rs, off.gpr, cache);
            if rt != 0 {
                let slot = cache.guest_to_slot[rt];
                if slot != u8::MAX {
                    emit_load_rcx64(code, rt, off.gpr, cache);
                    code.extend_from_slice(if op == BlockOp::Daddu {
                        &[0x48, 0x01, 0xC8] // add rax, rcx
                    } else {
                        &[0x48, 0x29, 0xC8] // sub rax, rcx
                    });
                } else {
                    let alu = if op == BlockOp::Daddu { 0x03 } else { 0x2B };
                    code.extend_from_slice(&[0x49, alu, 0x84, 0x24]);
                    emit_disp32(code, off.gpr + rt * 8);
                }
            }
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::And | BlockOp::Or | BlockOp::Xor | BlockOp::Nor => {
            if rd == 0 {
                return;
            }
            if op == BlockOp::And && (rs == 0 || rt == 0) {
                code.extend_from_slice(&[0x31, 0xC0]);
            } else {
                emit_load_gpr64(code, rs, off.gpr, cache);
                if rt != 0 {
                    let slot = cache.guest_to_slot[rt];
                    if slot != u8::MAX {
                        emit_load_rcx64(code, rt, off.gpr, cache);
                        code.extend_from_slice(match op {
                            BlockOp::And => &[0x48, 0x21, 0xC8], // and rax, rcx
                            BlockOp::Xor => &[0x48, 0x31, 0xC8], // xor rax, rcx
                            _ => &[0x48, 0x09, 0xC8],            // or rax, rcx
                        });
                    } else {
                        let alu = match op {
                            BlockOp::And => 0x23,
                            BlockOp::Xor => 0x33,
                            _ => 0x0B,
                        };
                        code.extend_from_slice(&[0x49, alu, 0x84, 0x24]);
                        emit_disp32(code, off.gpr + rt * 8);
                    }
                }
                if op == BlockOp::Nor {
                    // REX.W (0x48) + F7 /2 (D0) = not rax.
                    code.extend_from_slice(&[0x48, 0xF7, 0xD0]);
                }
            }
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::Slt | BlockOp::Sltu => {
            if rd == 0 {
                return;
            }
            if op == BlockOp::Sltu && rt == 0 {
                code.extend_from_slice(&[0x31, 0xC0]);
            } else if op == BlockOp::Slt && rt == 0 {
                emit_load_gpr64(code, rs, off.gpr, cache);
                code.extend_from_slice(&[
                    0x48, 0x85, 0xC0, // test rax, rax
                    0x0F, 0x98, 0xC0, // sets al
                    0x0F, 0xB6, 0xC0, // movzx eax, al
                ]);
            } else {
                emit_load_gpr64(code, rs, off.gpr, cache);
                let slot = cache.guest_to_slot[rt];
                if slot != u8::MAX {
                    emit_load_rcx64(code, rt, off.gpr, cache);
                    code.extend_from_slice(&[0x48, 0x39, 0xC8]); // cmp rax, rcx
                } else {
                    code.extend_from_slice(&[0x49, 0x3B, 0x84, 0x24]);
                    emit_disp32(code, off.gpr + rt * 8);
                }
                let setcc = if op == BlockOp::Slt { 0x9C } else { 0x92 };
                code.extend_from_slice(&[0x0F, setcc, 0xC0, 0x0F, 0xB6, 0xC0]);
            }
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::Mfhi | BlockOp::Mflo => {
            if rd == 0 {
                return;
            }
            let src = if op == BlockOp::Mfhi { off.hi } else { off.lo };
            code.extend_from_slice(&[0x49, 0x8B, 0x84, 0x24]);
            emit_disp32(code, src);
            emit_store_gpr(code, rd, off.gpr, cache);
        }
        BlockOp::Mthi | BlockOp::Mtlo => {
            let dst = if op == BlockOp::Mthi { off.hi } else { off.lo };
            emit_load_gpr64(code, rs, off.gpr, cache);
            code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]);
            emit_disp32(code, dst);
        }
        _ => unreachable!(),
    }
}

fn emit_load_gpr32(code: &mut Vec<u8>, reg: usize, gpr_off: usize, cache: &mut RunRegCache) {
    if reg == 0 {
        code.extend_from_slice(&[0x31, 0xC0]);
        return;
    }
    let slot = cache.guest_to_slot[reg] as usize;
    if slot < 5 {
        cache.ensure_loaded(code, slot, gpr_off);
        match SCRATCH_SLOTS[slot] {
            HostScratch::R8 => code.extend_from_slice(&[0x44, 0x89, 0xC0]),
            HostScratch::R9 => code.extend_from_slice(&[0x44, 0x89, 0xC8]),
            HostScratch::R10 => code.extend_from_slice(&[0x44, 0x89, 0xD0]),
            HostScratch::R11 => code.extend_from_slice(&[0x44, 0x89, 0xD8]),
            HostScratch::Rdx => code.extend_from_slice(&[0x89, 0xD0]),
        }
    } else {
        code.extend_from_slice(&[0x41, 0x8B, 0x84, 0x24]);
        emit_disp32(code, gpr_off + reg * 8);
    }
}

fn emit_load_gpr32_se(code: &mut Vec<u8>, reg: usize, gpr_off: usize, cache: &mut RunRegCache) {
    if reg == 0 {
        code.extend_from_slice(&[0x31, 0xC0]);
        return;
    }
    let slot = cache.guest_to_slot[reg] as usize;
    if slot < 5 {
        cache.ensure_loaded(code, slot, gpr_off);
        match SCRATCH_SLOTS[slot] {
            HostScratch::R8 => code.extend_from_slice(&[0x49, 0x63, 0xC0]),
            HostScratch::R9 => code.extend_from_slice(&[0x49, 0x63, 0xC1]),
            HostScratch::R10 => code.extend_from_slice(&[0x49, 0x63, 0xC2]),
            HostScratch::R11 => code.extend_from_slice(&[0x49, 0x63, 0xC3]),
            HostScratch::Rdx => code.extend_from_slice(&[0x48, 0x63, 0xC2]),
        }
    } else {
        code.extend_from_slice(&[0x49, 0x63, 0x84, 0x24]);
        emit_disp32(code, gpr_off + reg * 8);
    }
}

fn emit_load_gpr64(code: &mut Vec<u8>, reg: usize, gpr_off: usize, cache: &mut RunRegCache) {
    if reg == 0 {
        code.extend_from_slice(&[0x31, 0xC0]);
        return;
    }
    let slot = cache.guest_to_slot[reg] as usize;
    if slot < 5 {
        cache.ensure_loaded(code, slot, gpr_off);
        match SCRATCH_SLOTS[slot] {
            HostScratch::R8 => code.extend_from_slice(&[0x4C, 0x89, 0xC0]),
            HostScratch::R9 => code.extend_from_slice(&[0x4C, 0x89, 0xC8]),
            HostScratch::R10 => code.extend_from_slice(&[0x4C, 0x89, 0xD0]),
            HostScratch::R11 => code.extend_from_slice(&[0x4C, 0x89, 0xD8]),
            HostScratch::Rdx => code.extend_from_slice(&[0x48, 0x89, 0xD0]),
        }
    } else {
        emit_load_gpr64_mem(code, reg, gpr_off);
    }
}

fn emit_load_rcx32(code: &mut Vec<u8>, reg: usize, gpr_off: usize, cache: &mut RunRegCache) {
    if reg == 0 {
        code.extend_from_slice(&[0x31, 0xC9]);
        return;
    }
    let slot = cache.guest_to_slot[reg] as usize;
    if slot < 5 {
        cache.ensure_loaded(code, slot, gpr_off);
        match SCRATCH_SLOTS[slot] {
            HostScratch::R8 => code.extend_from_slice(&[0x44, 0x89, 0xC1]),
            HostScratch::R9 => code.extend_from_slice(&[0x44, 0x89, 0xC9]),
            HostScratch::R10 => code.extend_from_slice(&[0x44, 0x89, 0xD1]),
            HostScratch::R11 => code.extend_from_slice(&[0x44, 0x89, 0xD9]),
            HostScratch::Rdx => code.extend_from_slice(&[0x89, 0xD1]),
        }
    } else {
        emit_load_rcx32_mem(code, reg, gpr_off);
    }
}

fn emit_load_rcx64(code: &mut Vec<u8>, reg: usize, gpr_off: usize, cache: &mut RunRegCache) {
    if reg == 0 {
        code.extend_from_slice(&[0x31, 0xC9]);
        return;
    }
    let slot = cache.guest_to_slot[reg] as usize;
    if slot < 5 {
        cache.ensure_loaded(code, slot, gpr_off);
        match SCRATCH_SLOTS[slot] {
            HostScratch::R8 => code.extend_from_slice(&[0x4C, 0x89, 0xC1]),
            HostScratch::R9 => code.extend_from_slice(&[0x4C, 0x89, 0xC9]),
            HostScratch::R10 => code.extend_from_slice(&[0x4C, 0x89, 0xD1]),
            HostScratch::R11 => code.extend_from_slice(&[0x4C, 0x89, 0xD9]),
            HostScratch::Rdx => code.extend_from_slice(&[0x48, 0x89, 0xD1]),
        }
    } else {
        code.extend_from_slice(&[0x49, 0x8B, 0x8C, 0x24]);
        emit_disp32(code, gpr_off + reg * 8);
    }
}

fn emit_store_gpr(code: &mut Vec<u8>, reg: usize, gpr_off: usize, cache: &mut RunRegCache) {
    if reg == 0 {
        return;
    }
    let slot = cache.guest_to_slot[reg] as usize;
    if slot < 5 {
        match SCRATCH_SLOTS[slot] {
            HostScratch::R8 => code.extend_from_slice(&[0x49, 0x89, 0xC0]),
            HostScratch::R9 => code.extend_from_slice(&[0x49, 0x89, 0xC1]),
            HostScratch::R10 => code.extend_from_slice(&[0x49, 0x89, 0xC2]),
            HostScratch::R11 => code.extend_from_slice(&[0x49, 0x89, 0xC3]),
            HostScratch::Rdx => code.extend_from_slice(&[0x48, 0x89, 0xC2]),
        }
        cache.loaded[slot] = true;
        cache.dirty[slot] = true;
    } else {
        emit_store_gpr_mem(code, reg, gpr_off);
    }
}

fn emit_load_gpr64_mem(code: &mut Vec<u8>, register: usize, gpr_offset: usize) {
    if register == 0 {
        code.extend_from_slice(&[0x31, 0xC0]);
    } else {
        code.extend_from_slice(&[0x49, 0x8B, 0x84, 0x24]);
        emit_disp32(code, gpr_offset + register * 8);
    }
}

fn emit_load_rcx32_mem(code: &mut Vec<u8>, register: usize, gpr_offset: usize) {
    if register == 0 {
        code.extend_from_slice(&[0x31, 0xC9]);
    } else {
        code.extend_from_slice(&[0x41, 0x8B, 0x8C, 0x24]);
        emit_disp32(code, gpr_offset + register * 8);
    }
}

fn emit_store_gpr_mem(code: &mut Vec<u8>, register: usize, gpr_offset: usize) {
    if register != 0 {
        code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]);
        emit_disp32(code, gpr_offset + register * 8);
    }
}

fn emit_load_r13_r14(code: &mut Vec<u8>, off: &Offsets) {
    code.extend_from_slice(&[0x4D, 0x8B, 0xAC, 0x24]); // mov r13, [r12 + count]
    emit_disp32(code, off.count);
    code.extend_from_slice(&[0x4D, 0x8B, 0xB4, 0x24]); // mov r14, [r12 + next_event]
    emit_disp32(code, off.next_event);
}

fn emit_spill_r13(code: &mut Vec<u8>, off: &Offsets) {
    code.extend_from_slice(&[0x4D, 0x89, 0xAC, 0x24]); // mov [r12 + count], r13
    emit_disp32(code, off.count);
}

fn emit_store_abort_body(code: &mut Vec<u8>, retired: u32, epilogue_jumps: &mut Vec<usize>) {
    code.extend_from_slice(&[0x49, 0xFF, 0xC5]); // inc r13
    code.extend_from_slice(&[0x3C, 0x02]); // cmp al, 2
    let je_patch = emit_je_placeholder(code);

    let exc_val = retired | FLAG_STOP_CHAIN;
    code.push(0xB8);
    code.extend_from_slice(&exc_val.to_le_bytes());
    emit_jmp(code, epilogue_jumps);

    let ss_pos = code.len();
    patch_rel32(code, je_patch, ss_pos);
    let ss_val = retired | FLAG_SAVESTATE_LOADED | FLAG_STOP_CHAIN;
    code.push(0xB8);
    code.extend_from_slice(&ss_val.to_le_bytes());
    emit_jmp(code, epilogue_jumps);
}

fn helper_writes_gpr0(op: BlockOp, opcode: u32) -> bool {
    let rt = (opcode >> 16) & 0x1F;
    let rd = (opcode >> 11) & 0x1F;
    let rs = (opcode >> 21) & 0x1F;
    match op {
        BlockOp::Jalr => rd == 0,
        BlockOp::Addi => rt == 0,
        BlockOp::Load => rt == 0 && !matches!(opcode >> 26, 49 | 53),
        BlockOp::Store => rt == 0 && matches!(opcode >> 26, 56 | 60),
        BlockOp::Cop0 => rt == 0 && matches!(rs, 0 | 1),
        BlockOp::Cop1 => rt == 0 && matches!(rs, 0..=2),
        _ => false,
    }
}

fn emit_clear_gpr0(code: &mut Vec<u8>, gpr_offset: usize) {
    code.extend_from_slice(&[0x49, 0xC7, 0x84, 0x24]);
    emit_disp32(code, gpr_offset);
    code.extend_from_slice(&0u32.to_le_bytes());
}

fn emit_store_pc(code: &mut Vec<u8>, off: &Offsets, pc: u64, phys: u64) {
    for (offset, value) in [(off.pc, pc), (off.pc_phys, phys)] {
        code.extend_from_slice(&[0x48, 0xB8]);
        code.extend_from_slice(&value.to_le_bytes());
        code.extend_from_slice(&[0x49, 0x89, 0x84, 0x24]);
        emit_disp32(code, offset);
    }
}

fn emit_call_arg(code: &mut Vec<u8>, address: u64, opcode: u32) {
    code.extend_from_slice(&[0x4C, 0x89, 0xE1]); // mov rcx, r12
    code.push(0xBA); // mov edx, opcode
    code.extend_from_slice(&opcode.to_le_bytes());
    code.extend_from_slice(&[0x48, 0xB8]); // mov rax, address
    code.extend_from_slice(&address.to_le_bytes());
    code.extend_from_slice(&[0xFF, 0xD0]); // call rax
}

fn emit_call_no_arg(code: &mut Vec<u8>, address: u64) {
    code.extend_from_slice(&[0x4C, 0x89, 0xE1]);
    code.extend_from_slice(&[0x48, 0xB8]);
    code.extend_from_slice(&address.to_le_bytes());
    code.extend_from_slice(&[0xFF, 0xD0]);
}

/// Starts the cold path of the event check at `jcc_patch`: resumes right after the check when
/// `event_tick` handled the event, otherwise falls through to the block exit.
fn emit_event_tick(code: &mut Vec<u8>, jcc_patch: usize) {
    let pos = code.len();
    patch_rel32(code, jcc_patch, pos);
    code.extend_from_slice(&[0x41, 0xFF, 0x97]); // call [r15 + event_tick]
    let disp = std::mem::offset_of!(super::jit::JitRunCtx, event_tick) as i32;
    code.extend_from_slice(&disp.to_le_bytes());
    let resume = emit_je_placeholder(code);
    patch_rel32(code, resume, jcc_patch + 4);
}

fn emit_ja_placeholder(code: &mut Vec<u8>) -> usize {
    code.extend_from_slice(&[0x0F, 0x87]);
    let p = code.len();
    code.extend_from_slice(&0u32.to_le_bytes());
    p
}

fn emit_jae_placeholder(code: &mut Vec<u8>) -> usize {
    code.extend_from_slice(&[0x0F, 0x83]);
    let p = code.len();
    code.extend_from_slice(&0u32.to_le_bytes());
    p
}

fn emit_jnz_placeholder(code: &mut Vec<u8>) -> usize {
    code.extend_from_slice(&[0x0F, 0x85]);
    let p = code.len();
    code.extend_from_slice(&0u32.to_le_bytes());
    p
}

fn emit_je_placeholder(code: &mut Vec<u8>) -> usize {
    code.extend_from_slice(&[0x0F, 0x84]);
    let p = code.len();
    code.extend_from_slice(&0u32.to_le_bytes());
    p
}

fn emit_jmp(code: &mut Vec<u8>, patches: &mut Vec<usize>) {
    code.push(0xE9);
    patches.push(code.len());
    code.extend_from_slice(&0u32.to_le_bytes());
}

fn patch_rel32(code: &mut [u8], patch_offset: usize, target: usize) {
    BRANCHES.with_borrow_mut(|branches| branches.push((patch_offset, target)));
    let displacement = i32::try_from(target as i64 - (patch_offset as i64 + 4))
        .expect("block branch displacement must fit rel32");
    code[patch_offset..patch_offset + 4].copy_from_slice(&displacement.to_le_bytes());
}

fn emit_disp32(code: &mut Vec<u8>, offset: usize) {
    let displacement = i32::try_from(offset).expect("Device offset must fit disp32");
    code.extend_from_slice(&displacement.to_le_bytes());
}

fn helper_for(op: BlockOp) -> u64 {
    let address: unsafe extern "system" fn(*mut device::Device, u32) -> u8 = match op {
        BlockOp::Addi => block_addi,
        BlockOp::Load => block_load,
        BlockOp::Store => block_store,
        BlockOp::Cop0 => block_cop0,
        BlockOp::Cop1 => block_cop1,
        BlockOp::Cache => block_cache,
        BlockOp::Jr => block_jr,
        BlockOp::Jalr => block_jalr,
        BlockOp::PrimaryBranch => block_primary_branch,
        BlockOp::RegimmBranch => block_regimm_branch,
        BlockOp::Bc1 => block_bc1,
        _ => unreachable!(),
    };
    address as usize as u64
}

unsafe extern "system" fn cold_materialize_branch(
    device: *mut device::Device,
    branch_pc: u64,
    target_pc: u64,
    taken: u8,
) {
    let device = unsafe { &mut *device };
    device.cpu.pc = branch_pc;
    if taken != 0 {
        device.cpu.branch_state.state = if target_pc & 3 == 0 {
            device::cpu::State::Take
        } else {
            device::cpu::State::TakeAddressError
        };
        device.cpu.branch_state.pc = target_pc;
    } else {
        device.cpu.branch_state.state = device::cpu::State::NotTaken;
    }
}

unsafe extern "system" fn block_muldiv(device: *mut device::Device, opcode: u32) {
    let device = unsafe { &mut *device };
    match opcode & 0x3F {
        24 => device::cpu_instructions::mult(device, opcode),
        25 => device::cpu_instructions::multu(device, opcode),
        26 => device::cpu_instructions::div(device, opcode),
        27 => device::cpu_instructions::divu(device, opcode),
        28 => device::cpu_instructions::dmult(device, opcode),
        29 => device::cpu_instructions::dmultu(device, opcode),
        30 => device::cpu_instructions::ddiv(device, opcode),
        31 => device::cpu_instructions::ddivu(device, opcode),
        _ => unreachable!(),
    }
}

unsafe extern "system" fn block_load(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    match opcode >> 26 {
        26 => device::cpu_instructions::ldl(device, opcode),
        27 => device::cpu_instructions::ldr(device, opcode),
        32 => device::cpu_instructions::lb(device, opcode),
        33 => device::cpu_instructions::lh(device, opcode),
        34 => device::cpu_instructions::lwl(device, opcode),
        35 => device::cpu_instructions::lw(device, opcode),
        36 => device::cpu_instructions::lbu(device, opcode),
        37 => device::cpu_instructions::lhu(device, opcode),
        38 => device::cpu_instructions::lwr(device, opcode),
        39 => device::cpu_instructions::lwu(device, opcode),
        48 => device::cpu_instructions::ll(device, opcode),
        49 => device::cop1::lwc1(device, opcode),
        52 => device::cpu_instructions::lld(device, opcode),
        53 => device::cop1::ldc1(device, opcode),
        55 => device::cpu_instructions::ld(device, opcode),
        _ => unreachable!(),
    }
    super::tlb_flat::count_slow_mem(device, false);
    u8::from(device.cpu.branch_state.state == device::cpu::State::Exception)
}

unsafe extern "system" fn block_store(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    let pc_before = device.cpu.pc;
    let will_load_savestate = !retroachievements::is_hardcore_disallow_load()
        && device.netplay.is_none()
        && (device.ui.savestate.load_state || device.ui.savestate.load_rewind);

    match opcode >> 26 {
        40 => device::cpu_instructions::sb(device, opcode),
        41 => device::cpu_instructions::sh(device, opcode),
        42 => device::cpu_instructions::swl(device, opcode),
        43 => device::cpu_instructions::sw(device, opcode),
        44 => device::cpu_instructions::sdl(device, opcode),
        45 => device::cpu_instructions::sdr(device, opcode),
        46 => device::cpu_instructions::swr(device, opcode),
        56 => device::cpu_instructions::sc(device, opcode),
        57 => device::cop1::swc1(device, opcode),
        60 => device::cpu_instructions::scd(device, opcode),
        61 => device::cop1::sdc1(device, opcode),
        63 => device::cpu_instructions::sd(device, opcode),
        _ => unreachable!(),
    }
    super::tlb_flat::count_slow_mem(device, true);

    if device.cpu.branch_state.state == device::cpu::State::Exception {
        1
    } else if device.cpu.pc != pc_before
        || (will_load_savestate
            && !device.ui.savestate.load_state
            && !device.ui.savestate.load_rewind)
    {
        let _ = savestates::default_instruction as fn() -> _;
        2
    } else {
        0
    }
}

mod retroachievements {
    pub(super) fn is_hardcore_disallow_load() -> bool {
        crate::retroachievements::get_hardcore()
    }
}

// Exceptions return 1. I-cache ops (op & 3 == 0) also return 1 to end the chain cleanly,
// so code invalidated by this CACHE is fetched again instead of running from this block.
unsafe extern "system" fn block_cache(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    device::cpu_instructions::cache(device, opcode);
    u8::from(
        device.cpu.branch_state.state == device::cpu::State::Exception
            || (opcode >> 16) & 3 == 0,
    )
}

unsafe extern "system" fn block_addi(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    device::cpu_instructions::addi(device, opcode);
    u8::from(device.cpu.branch_state.state == device::cpu::State::Exception)
}

unsafe extern "system" fn block_cop0(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    device.cpu.cop0.instrs[((opcode >> 21) & 0x1F) as usize](device, opcode);
    u8::from(device.cpu.branch_state.state == device::cpu::State::Exception)
}

unsafe extern "system" fn block_cop1(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    device.cpu.cop1.instrs[((opcode >> 21) & 0x1F) as usize](device, opcode);
    u8::from(device.cpu.branch_state.state == device::cpu::State::Exception)
}

#[inline]
fn branch_exit_code(state: &device::cpu::State) -> u8 {
    u8::from(matches!(
        state,
        device::cpu::State::Exception | device::cpu::State::Discard
    ))
}

unsafe extern "system" fn block_jr(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    device::cpu_instructions::jr(device, opcode);
    branch_exit_code(&device.cpu.branch_state.state)
}

unsafe extern "system" fn block_jalr(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    device::cpu_instructions::jalr(device, opcode);
    branch_exit_code(&device.cpu.branch_state.state)
}

unsafe extern "system" fn block_primary_branch(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    match opcode >> 26 {
        2 => device::cpu_instructions::j(device, opcode),
        3 => device::cpu_instructions::jal(device, opcode),
        4 => device::cpu_instructions::beq(device, opcode),
        5 => device::cpu_instructions::bne(device, opcode),
        6 => device::cpu_instructions::blez(device, opcode),
        7 => device::cpu_instructions::bgtz(device, opcode),
        20 => device::cpu_instructions::beql(device, opcode),
        21 => device::cpu_instructions::bnel(device, opcode),
        22 => device::cpu_instructions::blezl(device, opcode),
        23 => device::cpu_instructions::bgtzl(device, opcode),
        _ => unreachable!(),
    }
    branch_exit_code(&device.cpu.branch_state.state)
}

unsafe extern "system" fn block_regimm_branch(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    match (opcode >> 16) & 0x1F {
        0 => device::cpu_instructions::bltz(device, opcode),
        1 => device::cpu_instructions::bgez(device, opcode),
        2 => device::cpu_instructions::bltzl(device, opcode),
        3 => device::cpu_instructions::bgezl(device, opcode),
        16 => device::cpu_instructions::bltzal(device, opcode),
        17 => device::cpu_instructions::bgezal(device, opcode),
        18 => device::cpu_instructions::bltzall(device, opcode),
        19 => device::cpu_instructions::bgezall(device, opcode),
        _ => unreachable!(),
    }
    branch_exit_code(&device.cpu.branch_state.state)
}

unsafe extern "system" fn block_bc1(device: *mut device::Device, opcode: u32) -> u8 {
    let device = unsafe { &mut *device };
    device.cpu.cop1.instrs[8](device, opcode);
    branch_exit_code(&device.cpu.branch_state.state)
}

unsafe extern "system" fn block_begin_delay(device: *mut device::Device) {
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
        _ => {}
    }
}
