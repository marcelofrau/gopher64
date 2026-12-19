// UWP-PORT: PC-only VR4300 differential oracle scaffolding and x86_64 block JIT. (D-22, D-23, D-28)
#[cfg(all(
    any(target_vendor = "uwp", test),
    target_os = "windows",
    target_arch = "x86_64"
))]
mod arena;
#[cfg(all(
    any(target_vendor = "uwp", test),
    target_os = "windows",
    target_arch = "x86_64"
))]
mod emit_x64;
#[cfg(test)]
mod exit;
#[cfg(any(target_vendor = "uwp", test))]
pub(crate) mod jit;
#[cfg(test)]
mod oracle;
pub(crate) mod scheduling;
#[cfg(any(target_vendor = "uwp", test))]
pub(crate) mod rsp_jit;
#[cfg(any(target_vendor = "uwp", test))]
pub(crate) mod tlb_flat;
#[cfg(all(test, target_os = "windows", target_arch = "x86_64"))]
mod tests;
