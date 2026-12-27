// UWP-PORT: netplay rooms without a server of our own. (D-46)
#![cfg_attr(test, allow(dead_code))]

#[cfg(target_vendor = "uwp")]
pub mod abi;
pub mod link;
pub mod lobby;
pub mod signal;
#[cfg(target_vendor = "uwp")]
pub mod stats;
#[cfg(target_vendor = "uwp")]
pub use abi::{configure_socket, poll_connecting};
