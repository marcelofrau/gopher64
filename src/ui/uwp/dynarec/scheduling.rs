// UWP-PORT: SP event dispatch and contiguous DMEM transfers (D-31).
use crate::device;

#[cfg(test)]
thread_local! {
    pub(super) static STOCK_EVENTS: std::cell::Cell<bool> =
        std::cell::Cell::new(std::env::var_os("GOPHER64_STOCK_EVENTS").is_some());
    pub(super) static STOCK_DMA: std::cell::Cell<bool> =
        std::cell::Cell::new(std::env::var_os("GOPHER64_STOCK_DMA").is_some());
}

#[inline]
pub(crate) fn select_inserted(dev: &mut device::Device, name: usize) -> bool {
    // Rescheduling the winner or inserting during dispatch can invalidate the cached minimum.
    if !already_selected(dev) {
        return false;
    }
    let cpu = &mut dev.cpu;
    let count = cpu.events[name].count;
    if count != u64::MAX && (count, name) < (cpu.next_event_count, cpu.next_event) {
        cpu.next_event = name;
        cpu.next_event_count = count;
    }
    true
}

#[inline]
pub(crate) fn already_selected(dev: &device::Device) -> bool {
    #[cfg(test)]
    if STOCK_EVENTS.get() || !super::jit::is_active_for(dev) {
        return false;
    }
    // Dispatch disabled the old winner. Every subsequent queue mutation recomputes the minimum.
    let cpu = &dev.cpu;
    let next = &cpu.events[cpu.next_event];
    next.enabled && next.count == cpu.next_event_count
}

#[inline]
pub(crate) fn copy_dmem<const TO_DRAM: bool>(
    dev: &mut device::Device,
    mem: u32,
    dram: u32,
    length: u32,
) -> bool {
    #[cfg(test)]
    if STOCK_DMA.get() || !super::jit::is_active_for(dev) {
        return false;
    }
    if mem + length > 4096 || dram + length > dev.rdram.mem.len() as u32 {
        return false;
    }
    let dmem = mem as usize..(mem + length) as usize;
    let rdram = dram as usize..(dram + length) as usize;
    let (src, dst) = if TO_DRAM {
        (&dev.rsp.mem[dmem], &mut dev.rdram.mem[rdram])
    } else {
        (&dev.rdram.mem[rdram], &mut dev.rsp.mem[dmem])
    };
    for (word, out) in src
        .as_chunks::<4>()
        .0
        .iter()
        .zip(dst.as_chunks_mut::<4>().0)
    {
        *out = u32::from_be_bytes(*word).to_ne_bytes();
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn stock_flags_disable_fast_paths() {
        let mut dev = device::Device::new(false);
        STOCK_EVENTS.set(true);
        assert!(!already_selected(&dev));
        assert!(!select_inserted(&mut dev, 0));
        STOCK_EVENTS.set(false);

        STOCK_DMA.set(true);
        assert!(!copy_dmem::<true>(&mut dev, 0, 0, 4));
        STOCK_DMA.set(false);
    }

    #[test]
    fn copy_dmem_rejects_out_of_bounds_without_jit() {
        let mut dev = device::Device::new(false);
        // Outside JIT activation, copy_dmem defers to the stock path.
        assert!(!copy_dmem::<true>(&mut dev, 0, 0, 4));
        assert!(!copy_dmem::<false>(&mut dev, 4096, 0, 4));
    }
}
