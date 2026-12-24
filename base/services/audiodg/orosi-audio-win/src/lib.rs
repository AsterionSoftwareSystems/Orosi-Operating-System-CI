// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Every Windows call and all unsafe code of the audio engine
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! The other crates stay free of unsafe code. Each block here says why it is sound.
#![no_std]
#![deny(unsafe_op_in_unsafe_fn)]

extern crate alloc;
#[cfg(test)]
extern crate std;

pub mod lock;
pub mod queue;

#[cfg(windows)]
pub mod caller;
#[cfg(windows)]
pub mod child;
#[cfg(windows)]
mod ffi;
#[cfg(windows)]
pub mod handle;
#[cfg(windows)]
pub mod pipe;
#[cfg(windows)]
pub mod port;
#[cfg(windows)]
pub mod rpc;
#[cfg(windows)]
pub mod shared;
#[cfg(windows)]
mod text;
#[cfg(windows)]
pub mod thread;
#[cfg(windows)]
pub mod wait;
