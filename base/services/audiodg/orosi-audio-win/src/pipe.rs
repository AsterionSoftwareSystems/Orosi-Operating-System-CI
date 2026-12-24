// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     One end of a pipe
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::ffi;
use crate::handle::{Handle, SystemError};
use core::ptr::null_mut;

/// The end that this process was started with, for requests (`Input`) or answers (`Output`).
#[derive(Clone, Copy, Debug)]
pub enum Standard {
    Input,
    Output,
}

#[derive(Debug)]
pub struct Pipe(Handle);

impl Pipe {
    /// Call it once for each end, because the value closes the handle.
    pub fn standard(which: Standard) -> Result<Self, SystemError> {
        let n = match which { Standard::Input => -10i32, Standard::Output => -11 };
        // SAFETY: reads a value of this process.
        Handle::new(unsafe { ffi::GetStdHandle(n as u32) }).map(Self)
    }

    pub fn from_handle(h: Handle) -> Self {
        Self(h)
    }

    /// Waits until `to` is full. `Ok(false)` means that the other side has closed the pipe between two messages.
    pub fn read(&self, to: &mut [u8]) -> Result<bool, SystemError> {
        const BROKEN: u32 = 109;
        let mut have = 0;
        while let Some(rest) = to.get_mut(have..).filter(|r| !r.is_empty()) {
            let mut n = 0;
            // SAFETY: `rest` is writable for its length, and the call returns only when it is done.
            let ok = unsafe { ffi::ReadFile(self.0.raw(), rest.as_mut_ptr(), rest.len() as u32, &mut n, null_mut()) } != 0;
            let error = if ok { SystemError(0) } else { SystemError::last() };
            if n == 0 {
                return if have == 0 && (ok || error.0 == BROKEN) { Ok(false) } else { Err(error) };
            }
            have += (n as usize).min(rest.len());
        }
        Ok(true)
    }

    pub fn write(&self, mut from: &[u8]) -> Result<(), SystemError> {
        while !from.is_empty() {
            let mut n = 0;
            // SAFETY: `from` is readable for its length, and the call returns only when it is done.
            if unsafe { ffi::WriteFile(self.0.raw(), from.as_ptr(), from.len() as u32, &mut n, null_mut()) } == 0 || n == 0 {
                return Err(SystemError::last());
            }
            from = from.get(n as usize..).unwrap_or(&[]);
        }
        Ok(())
    }
}
