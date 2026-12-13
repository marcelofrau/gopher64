// UWP-PORT: PC-only VR4300 differential oracle scaffolding and 1b JIT. (D-22, D-23)
#[cfg(any(target_vendor = "uwp", test))]
pub(crate) mod jit;
#[cfg(test)]
mod exit;
#[cfg(test)]
mod oracle;
