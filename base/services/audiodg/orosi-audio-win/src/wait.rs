// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Time and waiting
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::ffi;
use crate::handle::{Event, Handle, SystemError};
use core::ptr::null;

/// Performance counter.
pub fn now() -> u64 {
    let mut v = 0;
    // SAFETY: writes one value that lives here.
    unsafe { ffi::QueryPerformanceCounter(&mut v) };
    v as u64
}

/// Steps of the performance counter per second, never 0.
pub fn frequency() -> u64 {
    let mut v = 0;
    // SAFETY: writes one value that lives here.
    unsafe { ffi::QueryPerformanceFrequency(&mut v) };
    v.max(1) as u64
}

/// Milliseconds since the computer was started. Setting the clock does not change it.
pub fn milliseconds() -> u64 {
    // SAFETY: no arguments.
    unsafe { ffi::GetTickCount64() }
}

/// DLLs are told now that the program ends. All other threads are gone.
pub fn program_is_ending() -> bool {
    // SAFETY: no arguments.
    unsafe { ffi::RtlDllShutdownInProgress() != 0 }
}

pub struct Timer(Handle);

impl Timer {
    pub fn new() -> Result<Self, SystemError> {
        // SAFETY: no security attributes and no name.
        Handle::new(unsafe { ffi::CreateWaitableTimerW(null(), 0, null()) }).map(Self)
    }

    /// Fires once after `steps` of 100 ns. The time counts on while the clock of the system is set.
    pub fn after(&self, steps: u64) -> Result<(), SystemError> {
        let due = -(steps.min(i64::MAX as u64) as i64).max(1);
        // SAFETY: `due` lives here and is copied, and there is no completion routine.
        if unsafe { ffi::SetWaitableTimer(self.0.raw(), &due, 0, null(), null(), 0) } == 0 { Err(SystemError::last()) } else { Ok(()) }
    }

    /// Waits for the timer or one of the events, whichever comes first.
    pub fn wait_or(&self, a: &Event, b: &Event) -> Result<(), SystemError> {
        let h = [self.0.raw(), a.handle().raw(), b.handle().raw()];
        // SAFETY: three open handles.
        if unsafe { ffi::WaitForMultipleObjects(3, h.as_ptr(), 0, ffi::INFINITE) } > ffi::WAIT_OBJECT_0 + 2 { Err(SystemError::last()) } else { Ok(()) }
    }
}

/// Waits until the event is set. `false` if `ms` milliseconds have passed.
pub fn wait(event: &Event, ms: u32) -> bool {
    let h = event.handle().raw();
    // SAFETY: one open handle.
    unsafe { ffi::WaitForMultipleObjects(1, &h, 0, ms) == ffi::WAIT_OBJECT_0 }
}
