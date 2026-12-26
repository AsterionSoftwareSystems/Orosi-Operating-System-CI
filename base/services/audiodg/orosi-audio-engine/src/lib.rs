// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Streams and the mixing graph
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! The operating system is behind two small traits: `Port` is the shared memory and event of one stream, and `Device` is the
//! buffer that is heard. Opening a stream allocates; mixing never does.
#![no_std]
#![forbid(unsafe_code)]
// built without the heap, what only the allocating parts use is left over
#![cfg_attr(not(feature = "heap"), allow(dead_code, unused_imports))]

#[cfg(feature = "heap")]
extern crate alloc;
#[cfg(test)]
extern crate std;

pub mod history;
#[cfg(feature = "heap")]
pub mod mixer;
pub mod output;
pub mod packets;
pub mod place;
pub mod stream;
#[cfg(feature = "heap")]
pub mod tap;
pub mod work;
