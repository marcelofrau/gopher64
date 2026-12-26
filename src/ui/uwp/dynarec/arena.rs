// UWP-PORT: Dual-view RW/RX executable code arena for VR4300 x86_64 dynarec. (D-23, D-28)
// Primary path (proven in ../dosbox-pure-uwp commit a2fdf8d): one 32 MiB CreateFileMappingFromApp
// section (PAGE_EXECUTE_READWRITE | SEC_COMMIT, allowed by rescap:codeGeneration) mapped twice via
// MapViewOfFileFromApp: an RW view (FILE_MAP_ALL_ACCESS, which omits SECTION_MAP_EXECUTE_EXPLICIT)
// and an RX view (FILE_MAP_EXECUTE | FILE_MAP_READ). Blocks pack densely at 16-byte alignment with
// zero VirtualProtectFromApp / TLB-shootdown syscalls and full L1I cache-set spread.
// Fallback path: lazy 64 KiB VirtualAllocFromApp chunks with L1I cache-line coloring.

use std::sync::atomic::{AtomicU64, Ordering};

const PAGE_SIZE: usize = 4096;
const CHUNK_SIZE: usize = 65536;
const MAX_CHUNKS: usize = 2048; // 128 MiB fallback ceiling.
// GoldenEye and Perfect Dark fill 128 MiB during play; recompiling after the flush stalls a frame.
const DUAL_VIEW_SIZE: usize = 256 * 1024 * 1024;

const INVALID_HANDLE_VALUE: *mut std::ffi::c_void = -1isize as *mut std::ffi::c_void;
const MEM_RESERVE: u32 = 0x2000;
const MEM_COMMIT: u32 = 0x1000;
const MEM_RELEASE: u32 = 0x8000;
const PAGE_READWRITE: u32 = 0x04;
const PAGE_EXECUTE_READ: u32 = 0x20;
const PAGE_EXECUTE_READWRITE: u32 = 0x40;
const SEC_COMMIT: u32 = 0x0800_0000;
const FILE_MAP_READ: u32 = 0x0004;
const FILE_MAP_EXECUTE: u32 = 0x0020; // SECTION_MAP_EXECUTE_EXPLICIT (excluded from FILE_MAP_ALL_ACCESS)
const FILE_MAP_ALL_ACCESS: u32 = 0x000F_001F; // RW section access without execute-explicit

static ARENA_BYTES: AtomicU64 = AtomicU64::new(0);
static ARENA_FLUSHES: AtomicU64 = AtomicU64::new(0);
// 3 = dual-view RW/RX active (zero W^X flips), 2 = RX->RW allowed, 1 = unprobed, 0 = HVCI 1-page fallback.
static RX_TO_RW_STATE: AtomicU64 = AtomicU64::new(1);

#[cfg(any(test, target_vendor = "uwp"))]
pub(super) fn arena_kb() -> u64 {
    ARENA_BYTES.load(Ordering::Relaxed) / 1024
}

#[cfg(any(test, target_vendor = "uwp"))]
pub(super) fn arena_flushes() -> u64 {
    ARENA_FLUSHES.load(Ordering::Relaxed)
}

#[cfg(target_vendor = "uwp")]
pub(super) fn rx_to_rw_state() -> u64 {
    RX_TO_RW_STATE.load(Ordering::Relaxed)
}

#[cfg(not(target_vendor = "uwp"))]
#[link(name = "windowsapp")]
unsafe extern "system" {
    fn CreateFileMappingFromApp(
        hfile: *mut std::ffi::c_void,
        attributes: *const std::ffi::c_void,
        protection: u32,
        maximum_size: u64,
        name: *const u16,
    ) -> *mut std::ffi::c_void;
    fn MapViewOfFileFromApp(
        mapping: *mut std::ffi::c_void,
        desired_access: u32,
        file_offset: u64,
        bytes_to_map: usize,
    ) -> *mut std::ffi::c_void;
}

#[cfg(not(target_vendor = "uwp"))]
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
    fn UnmapViewOfFile(base_address: *const std::ffi::c_void) -> i32;
    fn CloseHandle(object: *mut std::ffi::c_void) -> i32;
}

#[cfg(target_vendor = "uwp")]
#[link(name = "windowsapp")]
unsafe extern "system" {
    fn CreateFileMappingFromApp(
        hfile: *mut std::ffi::c_void,
        attributes: *const std::ffi::c_void,
        protection: u32,
        maximum_size: u64,
        name: *const u16,
    ) -> *mut std::ffi::c_void;
    fn MapViewOfFileFromApp(
        mapping: *mut std::ffi::c_void,
        desired_access: u32,
        file_offset: u64,
        bytes_to_map: usize,
    ) -> *mut std::ffi::c_void;
    fn UnmapViewOfFile(base_address: *const std::ffi::c_void) -> i32;
    fn CloseHandle(object: *mut std::ffi::c_void) -> i32;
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

struct DualViewSection {
    section: *mut std::ffi::c_void,
    rw_base: *mut u8,
    rx_base: *const u8,
    capacity: usize,
    cursor: usize,
    // `publish_split` keeps cold code in hot_end..capacity. Without it, hot_end == capacity.
    hot_end: usize,
    cold_cursor: usize,
}

impl DualViewSection {
    fn try_create(capacity: usize) -> Option<Self> {
        // SAFETY: pagefile-backed RWX section mapped as separate RW and RX views (never RW+RX in one view).
        unsafe {
            let section = CreateFileMappingFromApp(
                INVALID_HANDLE_VALUE,
                std::ptr::null(),
                PAGE_EXECUTE_READWRITE | SEC_COMMIT,
                capacity as u64,
                std::ptr::null(),
            );
            if section.is_null() {
                return None;
            }
            let rw = MapViewOfFileFromApp(section, FILE_MAP_ALL_ACCESS, 0, 0);
            let rx = if rw.is_null() {
                std::ptr::null_mut()
            } else {
                MapViewOfFileFromApp(section, FILE_MAP_EXECUTE | FILE_MAP_READ, 0, 0)
            };
            if rw.is_null() || rx.is_null() {
                if !rx.is_null() {
                    let _ = UnmapViewOfFile(rx.cast_const());
                }
                if !rw.is_null() {
                    let _ = UnmapViewOfFile(rw.cast_const());
                }
                let _ = CloseHandle(section);
                return None;
            }
            Some(Self {
                section,
                rw_base: rw.cast(),
                rx_base: rx.cast_const().cast(),
                capacity,
                cursor: 0,
                hot_end: capacity,
                cold_cursor: capacity,
            })
        }
    }

    #[inline]
    fn publish(&mut self, code: &[u8], track_stats: bool) -> Option<*const u8> {
        let aligned = (self.cursor + 15) & !15;
        let end = aligned.checked_add(code.len())?;
        if end > self.hot_end {
            return None;
        }
        // SAFETY: aligned..end lies within the mapped RW and RX views of `self.section`.
        unsafe {
            let dst_rw = self.rw_base.add(aligned);
            let dst_rx = self.rx_base.add(aligned);
            std::ptr::copy_nonoverlapping(code.as_ptr(), dst_rw, code.len());
            std::sync::atomic::fence(Ordering::SeqCst);
            let _ = flush_icache(dst_rx.cast(), code.len());
            self.cursor = end;
            if track_stats {
                ARENA_BYTES.store(end as u64, Ordering::Relaxed);
            }
            Some(dst_rx)
        }
    }

    /// Publishes `code` with the bytes in `cold` moved to a separate region, so that the code that
    /// normally runs is dense in the instruction cache and TLB. `branches` lists each (disp32
    /// offset, target offset). Returns the hot start; hot bytes after `cold` follow the earlier ones.
    fn publish_split(
        &mut self,
        code: &mut [u8],
        cold: &std::ops::Range<usize>,
        branches: &[(usize, usize)],
        track_stats: bool,
    ) -> Option<*const u8> {
        if self.hot_end == self.capacity {
            self.hot_end = (self.capacity / 2).max(self.cursor);
            self.cold_cursor = self.hot_end;
        }
        let hot = (self.cursor + 15) & !15;
        let hot_len = code.len() - cold.len();
        let cold_at = self.cold_cursor;
        if hot + hot_len > self.hot_end || cold_at + cold.len() > self.capacity {
            return None;
        }
        let place = |off: usize| {
            if off < cold.start {
                hot + off
            } else if off < cold.end {
                cold_at + (off - cold.start)
            } else {
                hot + off - cold.len()
            }
        };
        for &(disp, target) in branches {
            let rel = place(target) as i64 - (place(disp) as i64 + 4);
            code[disp..disp + 4].copy_from_slice(&i32::try_from(rel).ok()?.to_le_bytes());
        }
        for range in [0..cold.start, cold.clone(), cold.end..code.len()] {
            if range.is_empty() {
                continue;
            }
            let at = place(range.start);
            // SAFETY: both regions were bounds-checked above and belong to `self.section`.
            unsafe {
                std::ptr::copy_nonoverlapping(code[range.clone()].as_ptr(), self.rw_base.add(at), range.len());
                std::sync::atomic::fence(Ordering::SeqCst);
                let _ = flush_icache(self.rx_base.add(at).cast(), range.len());
            }
        }
        self.cursor = hot + hot_len;
        self.cold_cursor = cold_at + cold.len();
        if track_stats {
            let used = self.cursor + (self.cold_cursor - self.hot_end);
            ARENA_BYTES.store(used as u64, Ordering::Relaxed);
        }
        // SAFETY: `hot` lies within the mapped view.
        Some(unsafe { self.rx_base.add(hot) })
    }

    fn reset_cursor(&mut self, track_stats: bool) {
        let used = self.cursor;
        self.cursor = 0;
        if used > 0 {
            let _ = flush_icache(self.rx_base.cast(), used);
        }
        if self.cold_cursor > self.hot_end {
            // SAFETY: hot_end..cold_cursor lies within the mapped view.
            let _ = flush_icache(unsafe { self.rx_base.add(self.hot_end).cast() }, self.cold_cursor - self.hot_end);
            self.cold_cursor = self.hot_end;
        }
        if track_stats {
            ARENA_BYTES.store(0, Ordering::Relaxed);
        }
    }
}

impl Drop for DualViewSection {
    fn drop(&mut self) {
        // SAFETY: rw_base, rx_base, and section were created by DualViewSection::try_create.
        unsafe {
            let _ = UnmapViewOfFile(self.rx_base.cast());
            let _ = UnmapViewOfFile(self.rw_base.cast_const().cast());
            let _ = CloseHandle(self.section);
        }
    }
}

pub(super) struct CodeArena {
    dual_view: Option<DualViewSection>,
    dual_view_size: usize,
    dual_view_probed: bool,
    track_global_stats: bool,
    chunks: Vec<*mut u8>,
    chunk_offset: usize,
    sealed_page_end: usize,
    color_idx: usize,
    rx_to_rw_ok: bool,
}

impl CodeArena {
    pub(super) const fn new() -> Self {
        Self {
            dual_view: None,
            dual_view_size: DUAL_VIEW_SIZE,
            dual_view_probed: false,
            track_global_stats: true,
            chunks: Vec::new(),
            chunk_offset: 0,
            sealed_page_end: 0,
            color_idx: 0,
            rx_to_rw_ok: true,
        }
    }

    pub(super) const fn with_dual_view_size(dual_view_size: usize) -> Self {
        Self {
            dual_view: None,
            dual_view_size,
            dual_view_probed: false,
            track_global_stats: false,
            chunks: Vec::new(),
            chunk_offset: 0,
            sealed_page_end: 0,
            color_idx: 0,
            rx_to_rw_ok: true,
        }
    }

    /// Patches a 32-bit relative displacement (`E9 <rel32>`) in-place through the writable view
    /// of the dual-view section without changing page protections.
    #[inline]
    pub(super) fn patch_rel32(&self, disp32_rx: *const u8, target_rx: *const u8) -> bool {
        let Some(dv) = &self.dual_view else {
            return false;
        };
        let base = dv.rx_base as usize;
        let addr = disp32_rx as usize;
        if addr < base || addr.saturating_add(4) > base + dv.cursor {
            return false;
        }
        let next_ip = addr + 4;
        let rel = (target_rx as isize).wrapping_sub(next_ip as isize);
        let Ok(rel32) = i32::try_from(rel) else {
            return false;
        };
        let off = addr - base;
        // SAFETY: `off..off + 4` is within `0..dv.cursor` of the mapped RW and RX views.
        unsafe {
            std::ptr::write_unaligned(dv.rw_base.add(off).cast::<i32>(), rel32.to_le());
            let _ = flush_icache(disp32_rx.cast(), 4);
        }
        true
    }

    pub(super) fn is_full(&self) -> bool {
        if let Some(dv) = &self.dual_view {
            return dv.cursor + 4096 > dv.hot_end
                || (dv.hot_end < dv.capacity && dv.cold_cursor + 4096 > dv.capacity);
        }
        if self.chunks.len() < MAX_CHUNKS {
            return false;
        }
        if self.rx_to_rw_ok {
            self.chunk_offset + 64 > CHUNK_SIZE
        } else {
            self.sealed_page_end >= CHUNK_SIZE
        }
    }

    pub(super) fn record_capacity_flush(&mut self) {
        if self.track_global_stats {
            ARENA_FLUSHES.fetch_add(1, Ordering::Relaxed);
        }
        if let Some(dv) = &mut self.dual_view {
            dv.reset_cursor(self.track_global_stats);
        } else {
            self.clear_chunks();
        }
    }

    #[cfg(test)]
    pub(super) fn clear(&mut self) {
        if let Some(dv) = &mut self.dual_view {
            dv.reset_cursor(self.track_global_stats);
        }
        self.clear_chunks();
    }

    fn clear_chunks(&mut self) {
        for chunk in self.chunks.drain(..) {
            free_raw(chunk.cast());
        }
        if self.dual_view.is_none() && self.track_global_stats {
            ARENA_BYTES.store(0, Ordering::Relaxed);
        }
        self.chunk_offset = 0;
        self.sealed_page_end = 0;
    }

    /// Publishes a block with its `cold` bytes kept apart. Returns the block start and how far the
    /// bytes after `cold` moved towards it.
    pub(super) fn publish_split(
        &mut self,
        code: &mut [u8],
        cold: &std::ops::Range<usize>,
        branches: &[(usize, usize)],
    ) -> Result<(*const u8, usize), &'static str> {
        if code.is_empty() || code.len() > CHUNK_SIZE {
            return Err("generated block size out of chunk bounds");
        }
        self.probe_dual_view();
        #[cfg(test)]
        {
            static OFF: std::sync::LazyLock<bool> =
                std::sync::LazyLock::new(|| std::env::var_os("GOPHER64_OLD_CODE_LAYOUT").is_some());
            if *OFF {
                return self.publish(code).map(|ptr| (ptr, 0));
            }
        }
        match &mut self.dual_view {
            Some(dv) => dv
                .publish_split(code, cold, branches, self.track_global_stats)
                .map(|ptr| (ptr, cold.len()))
                .ok_or("code arena full"),
            None => self.publish(code).map(|ptr| (ptr, 0)),
        }
    }

    fn probe_dual_view(&mut self) {
        if !self.dual_view_probed {
            self.dual_view_probed = true;
            #[cfg(test)]
            if self.track_global_stats
                && let Ok(mb) = std::env::var("GOPHER64_ARENA_MB")
            {
                self.dual_view_size = mb.parse::<usize>().unwrap() * 1024 * 1024;
            }
            if let Some(dv) = DualViewSection::try_create(self.dual_view_size)
                .or_else(|| DualViewSection::try_create(self.dual_view_size / 2))
            {
                if self.track_global_stats {
                    RX_TO_RW_STATE.store(3, Ordering::Relaxed);
                }
                self.dual_view = Some(dv);
            }
        }
    }

    pub(super) fn publish(&mut self, code: &[u8]) -> Result<*const u8, &'static str> {
        if code.is_empty() || code.len() > CHUNK_SIZE {
            return Err("generated block size out of chunk bounds");
        }
        self.probe_dual_view();

        if let Some(dv) = &mut self.dual_view {
            return dv
                .publish(code, self.track_global_stats)
                .ok_or("code arena full");
        }

        // Fallback path if dual-view section mapping is unavailable.
        if self.chunks.is_empty() {
            self.push_chunk()?;
        }

        let color_pad = if self.rx_to_rw_ok || code.len() > PAGE_SIZE / 2 {
            0
        } else {
            // Spread fallback block entry addresses across all 32 L1I cache sets in lower half-page.
            let c = (self.color_idx & 31) * 64;
            self.color_idx = self.color_idx.wrapping_add(1);
            c
        };

        let mut cursor = if self.rx_to_rw_ok {
            (self.chunk_offset + 15) & !15
        } else {
            self.sealed_page_end + color_pad
        };

        if cursor + code.len() > CHUNK_SIZE {
            self.push_chunk()?;
            cursor = color_pad;
        }

        let mut first_page = (cursor / PAGE_SIZE) * PAGE_SIZE;
        if first_page < self.sealed_page_end {
            let chunk_base = *self.chunks.last().unwrap();
            // SAFETY: first_page..sealed_page_end is page-aligned within the owned 64 KiB chunk.
            let unseal_ptr = unsafe { chunk_base.add(first_page).cast() };
            let unseal_len = self.sealed_page_end - first_page;
            if self.rx_to_rw_ok && protect_rw(unseal_ptr, unseal_len) {
                RX_TO_RW_STATE.store(2, Ordering::Relaxed);
            } else {
                self.rx_to_rw_ok = false;
                RX_TO_RW_STATE.store(0, Ordering::Relaxed);
                let colored =
                    self.sealed_page_end + ((self.color_idx & 31) * 64).min(PAGE_SIZE / 2);
                self.color_idx = self.color_idx.wrapping_add(1);
                if colored + code.len() <= CHUNK_SIZE {
                    cursor = colored;
                    first_page = self.sealed_page_end;
                } else {
                    self.push_chunk()?;
                    cursor = 0;
                    first_page = 0;
                }
            }
        }

        let end_page = (cursor + code.len()).div_ceil(PAGE_SIZE) * PAGE_SIZE;
        let span_bytes = end_page - first_page;
        let chunk_base = *self.chunks.last().unwrap();
        // SAFETY: first_page..end_page is RW within chunk_base.
        let dst = unsafe { chunk_base.add(cursor) };
        let span_ptr = unsafe { chunk_base.add(first_page).cast() };
        unsafe { std::ptr::copy_nonoverlapping(code.as_ptr(), dst, code.len()) };

        protect_rx(span_ptr, span_bytes)?;
        if !flush_icache(dst.cast_const().cast(), code.len()) {
            return Err("FlushInstructionCache failed");
        }

        self.chunk_offset = cursor + code.len();
        self.sealed_page_end = end_page;
        Ok(dst.cast_const())
    }

    fn push_chunk(&mut self) -> Result<(), &'static str> {
        if self.chunks.len() >= MAX_CHUNKS {
            return Err("code arena full");
        }
        let ptr = allocate_rw(CHUNK_SIZE)?;
        self.chunks.push(ptr.cast());
        ARENA_BYTES.store((self.chunks.len() * CHUNK_SIZE) as u64, Ordering::Relaxed);
        self.chunk_offset = 0;
        self.sealed_page_end = 0;
        Ok(())
    }
}

impl Drop for CodeArena {
    fn drop(&mut self) {
        self.clear_chunks();
    }
}

pub(super) struct SinglePageCode<F: Copy> {
    memory: *mut std::ffi::c_void,
    pub(super) handler: F,
}

unsafe impl<F: Copy> Send for SinglePageCode<F> {}
unsafe impl<F: Copy> Sync for SinglePageCode<F> {}

impl<F: Copy> SinglePageCode<F> {
    pub(super) fn new(code: &[u8]) -> Result<Self, String> {
        debug_assert_eq!(std::mem::size_of::<F>(), std::mem::size_of::<*const ()>());
        if code.is_empty() || code.len() > PAGE_SIZE {
            return Err("generated handler out of single-page bounds".into());
        }
        let memory = allocate_rw(PAGE_SIZE).map_err(String::from)?;
        // SAFETY: memory is an owned RW page and code fits within PAGE_SIZE.
        unsafe { std::ptr::copy_nonoverlapping(code.as_ptr(), memory.cast(), code.len()) };
        if let Err(err) = protect_rx(memory, PAGE_SIZE) {
            free_raw(memory);
            return Err(err.into());
        }
        if !flush_icache(memory.cast_const(), code.len()) {
            free_raw(memory);
            return Err("FlushInstructionCache failed".into());
        }
        // SAFETY: F is a function pointer verified equal in size to a raw pointer.
        let handler = unsafe { std::mem::transmute_copy::<*mut std::ffi::c_void, F>(&memory) };
        Ok(Self { memory, handler })
    }
}

impl<F: Copy> Drop for SinglePageCode<F> {
    fn drop(&mut self) {
        free_raw(self.memory);
    }
}

#[cfg(not(target_vendor = "uwp"))]
fn allocate_rw(size: usize) -> Result<*mut std::ffi::c_void, &'static str> {
    // SAFETY: standard Win32 RW virtual allocation.
    let memory = unsafe {
        VirtualAlloc(
            std::ptr::null_mut(),
            size,
            MEM_RESERVE | MEM_COMMIT,
            PAGE_READWRITE,
        )
    };
    if memory.is_null() {
        Err("VirtualAlloc failed")
    } else {
        Ok(memory)
    }
}

#[cfg(target_vendor = "uwp")]
fn allocate_rw(size: usize) -> Result<*mut std::ffi::c_void, &'static str> {
    // SAFETY: AppContainer RW virtual allocation.
    let memory = unsafe {
        VirtualAllocFromApp(
            std::ptr::null_mut(),
            size,
            MEM_RESERVE | MEM_COMMIT,
            PAGE_READWRITE,
        )
    };
    if memory.is_null() {
        Err("VirtualAllocFromApp failed")
    } else {
        Ok(memory)
    }
}

#[cfg(not(target_vendor = "uwp"))]
fn protect_rw(memory: *mut std::ffi::c_void, size: usize) -> bool {
    let mut old = 0;
    // SAFETY: memory points to committed pages inside an owned chunk.
    unsafe { VirtualProtect(memory, size, PAGE_READWRITE, &mut old) != 0 }
}

#[cfg(target_vendor = "uwp")]
fn protect_rw(memory: *mut std::ffi::c_void, size: usize) -> bool {
    let mut old = 0;
    // SAFETY: memory points to committed pages inside an owned chunk.
    unsafe { VirtualProtectFromApp(memory, size, PAGE_READWRITE, &mut old) != 0 }
}

#[cfg(not(target_vendor = "uwp"))]
fn protect_rx(memory: *mut std::ffi::c_void, size: usize) -> Result<(), &'static str> {
    let mut old = 0;
    // SAFETY: memory points to RW pages owned by the arena/caller.
    if unsafe { VirtualProtect(memory, size, PAGE_EXECUTE_READ, &mut old) } == 0 {
        Err("VirtualProtect failed")
    } else if old != PAGE_READWRITE {
        Err("unexpected previous page protection before RX")
    } else {
        Ok(())
    }
}

#[cfg(target_vendor = "uwp")]
fn protect_rx(memory: *mut std::ffi::c_void, size: usize) -> Result<(), &'static str> {
    let mut old = 0;
    // SAFETY: memory points to RW pages owned by the arena/caller.
    if unsafe { VirtualProtectFromApp(memory, size, PAGE_EXECUTE_READ, &mut old) } == 0 {
        Err("VirtualProtectFromApp failed")
    } else if old != PAGE_READWRITE {
        Err("unexpected previous page protection before RX")
    } else {
        Ok(())
    }
}

fn flush_icache(memory: *const std::ffi::c_void, size: usize) -> bool {
    // SAFETY: memory..memory+size was just finalized as RX.
    unsafe { FlushInstructionCache(GetCurrentProcess(), memory, size) != 0 }
}

fn free_raw(memory: *mut std::ffi::c_void) {
    if !memory.is_null() {
        // SAFETY: memory is the base of an allocation returned by VirtualAlloc/VirtualAllocFromApp.
        let _ = unsafe { VirtualFree(memory, 0, MEM_RELEASE) };
    }
}
