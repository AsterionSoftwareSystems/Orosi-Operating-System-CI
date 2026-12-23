// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Signal processing without any operating system calls
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Everything here works on private memory of the engine: shared buffers are copied before they reach this crate.
//! Constructors may allocate. Functions that run while mixing never do, and their work depends only on the slice lengths.
#![no_std]
#![forbid(unsafe_code)]

extern crate alloc;
#[cfg(test)]
extern crate std;

pub mod channels;
pub mod format;
pub mod limit;
pub mod mix;
pub mod resample;

/// Most channels a stream or a device may have.
pub const MAX_CHANNELS: usize = 8;
