// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Threads of the service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::ffi;
use crate::handle::{Handle, SystemError};
use crate::text::Text;
use core::ffi::c_void;
use core::ptr::{null, null_mut};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Priority {
    High,
    /// Above `High`, for a thread that watches others and never works for long.
    Highest,
}

/// `false` if the system does not allow it.
pub fn set_priority(p: Priority) -> bool {
    let p = match p { Priority::High => ffi::THREAD_PRIORITY_HIGHEST, Priority::Highest => ffi::THREAD_PRIORITY_TIME_CRITICAL };
    // SAFETY: the handle of the calling thread needs no closing.
    unsafe { ffi::SetThreadPriority(ffi::GetCurrentThread(), p) != 0 }
}

/// The calling thread gets processor time in time, and the system keeps something back for all others, also if the thread
/// runs away. Lasts as long as this value, which must stay on its thread.
pub struct RealTime(ffi::Raw);

impl RealTime {
    /// `None` if the system does not offer it. The thread then has a high priority.
    pub fn begin() -> Option<Self> {
        let name = Text::<16>::new("Pro Audio");
        let mut task = 0;
        // SAFETY: a name that ends with zero, and a place for the number of the task.
        let h = unsafe { ffi::AvSetMmThreadCharacteristicsW(name.pointer().ok()?, &mut task) };
        if h.is_null() {
            set_priority(Priority::High);
            return None;
        }
        Some(Self(h))
    }
}

impl Drop for RealTime {
    fn drop(&mut self) {
        // SAFETY: the handle came from the call above and is given back once. The pointer in it keeps the value on its thread.
        unsafe { ffi::AvRevertMmThreadCharacteristics(self.0) };
    }
}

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
