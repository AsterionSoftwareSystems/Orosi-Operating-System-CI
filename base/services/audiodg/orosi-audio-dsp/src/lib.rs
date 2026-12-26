// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Signal processing without any operating system calls
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Everything here works on private memory of the engine: shared buffers are copied before they reach this crate.
//! Constructors may allocate. Functions that run while mixing never do, and their work depends only on the slice lengths.
#![no_std]
#![forbid(unsafe_code)]
// built without the heap, what only the allocating parts use is left over
#![cfg_attr(not(feature = "heap"), allow(dead_code, unused_imports))]

#[cfg(feature = "heap")]
extern crate alloc;
#[cfg(test)]
extern crate std;

pub mod channels;
pub mod format;
#[cfg(feature = "heap")]
pub mod limit;
pub mod mix;
pub mod resample;

/// Most channels a stream or a device may have.
pub const MAX_CHANNELS: usize = 8;

/// Why something cannot be made.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Refused {
    Unsupported,
    NoMemory,
}

#[cfg(feature = "heap")]
/// Memory for `n` values. A program chooses the size through its format, so running out is an answer here and not the end of the engine.
pub fn zeroed<T: Copy + Default>(n: usize) -> Result<alloc::vec::Vec<T>, Refused> {
    let mut v = alloc::vec::Vec::new();
    v.try_reserve_exact(n).map_err(|_| Refused::NoMemory)?;
    v.resize(n, T::default());
    Ok(v)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn too_much_memory_is_an_answer() {
        assert_eq!(zeroed::<f32>(usize::MAX / 16), Err(Refused::NoMemory));
        assert_eq!(zeroed::<u8>(usize::MAX), Err(Refused::NoMemory));
        assert_eq!(zeroed::<u8>(3), Ok(std::vec![0, 0, 0]));
    }
}
