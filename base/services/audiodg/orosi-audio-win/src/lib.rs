// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Every Windows call and all unsafe code of the audio engine
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! The other crates stay free of unsafe code. Each block here says why it is sound.
#![no_std]
#![deny(unsafe_op_in_unsafe_fn)]
// built without the heap, what only the allocating parts use is left over
#![cfg_attr(not(feature = "heap"), allow(dead_code, unused_imports))]

#[cfg(feature = "heap")]
extern crate alloc;
#[cfg(test)]
extern crate std;

pub mod lock;
#[cfg(feature = "heap")]
pub mod queue;

#[cfg(all(windows, not(build_machine)))]
pub mod caller;
#[cfg(all(windows, not(build_machine)))]
pub mod calls;
#[cfg(all(windows, not(build_machine)))]
pub mod child;
#[cfg(all(windows, not(build_machine)))]
pub mod device;
#[cfg(all(windows, not(build_machine)))]
pub mod events;
#[cfg(all(windows, not(build_machine)))]
mod ffi;
#[cfg(all(windows, not(build_machine)))]
pub mod handle;
#[cfg(all(windows, not(build_machine)))]
pub mod levels;
#[cfg(all(windows, not(build_machine)))]
#[cfg(feature = "heap")]
mod line;
#[cfg(all(windows, not(build_machine)))]
pub mod listeners;
#[cfg(all(windows, not(build_machine)))]
pub mod mixer;
#[cfg(all(windows, not(build_machine)))]
pub mod pages;
#[cfg(all(windows, not(build_machine)))]
pub mod pin;
#[cfg(all(windows, not(build_machine)))]
pub mod pipe;
#[cfg(all(windows, not(build_machine)))]
#[cfg(feature = "heap")]
pub mod port;
#[cfg(all(windows, not(build_machine)))]
pub mod rpc;
#[cfg(all(windows, not(build_machine)))]
pub mod shared;
#[cfg(all(windows, not(build_machine)))]
mod text;
#[cfg(all(windows, not(build_machine)))]
pub mod thread;
#[cfg(all(windows, not(build_machine)))]
pub mod wait;
