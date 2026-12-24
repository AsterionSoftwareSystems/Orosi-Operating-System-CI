// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Threads of the service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::ffi;
use crate::handle::{Handle, SystemError};
use core::ffi::c_void;
use core::ptr::{null, null_mut};

pub struct Thread(Handle);

impl Thread {
    pub fn start(f: fn()) -> Result<Self, SystemError> {
        unsafe extern "system" fn run(f: *mut c_void) -> u32 {
            // SAFETY: `f` is the function that `start` was given; both are pointers of the same size.
            let f: fn() = unsafe { core::mem::transmute(f) };
            f();
            0
        }
        // SAFETY: `run` turns the argument back into the function.
        Handle::new(unsafe { ffi::CreateThread(null(), 0, run, f as *mut c_void, 0, null_mut()) }).map(Self)
    }

    /// Waits until it has ended, at most `ms` milliseconds.
    pub fn wait(&self, ms: u32) -> bool {
        // SAFETY: one open handle.
        unsafe { ffi::WaitForMultipleObjects(1, &self.0.raw(), 0, ms) == ffi::WAIT_OBJECT_0 }
    }
}
