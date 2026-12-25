// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Handles that close themselves
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::ffi;
use core::num::NonZeroU32;
use core::ptr::{null, NonNull};

/// The error code of a system function.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct SystemError(pub u32);

impl SystemError {
    pub(crate) fn last() -> Self {
        // SAFETY: no arguments, reads a value of this thread.
        Self(unsafe { ffi::GetLastError() })
    }
}

/// A handle that belongs to this value alone.
#[derive(Debug)]
pub struct Handle(NonNull<core::ffi::c_void>);

// SAFETY: a handle is a number that every thread of the process may use.
unsafe impl Send for Handle {}
unsafe impl Sync for Handle {}

impl Handle {
    pub(crate) fn new(h: ffi::Raw) -> Result<Self, SystemError> {
        match NonNull::new(h) {
            Some(p) if h as isize != -1 => Ok(Self(p)),
            _ => Err(SystemError::last()),
        }
    }

    /// Takes over a handle that another process has made for this one and passed as a number.
    ///
    /// # Safety
    /// The number was given to this process for this use, and nothing else here closes it.
    pub unsafe fn from_number(n: NonZeroU32) -> Self {
        // handles of 64-bit processes have 32 significant bits and are sign-extended
        Self(unsafe { NonNull::new_unchecked(n.get() as i32 as isize as ffi::Raw) })
    }

    /// One more handle to the same object, with the same rights.
    pub fn duplicate(&self) -> Result<Self, SystemError> {
        let mut h = core::ptr::null_mut();
        // SAFETY: open handles and a place for the result.
        if unsafe { ffi::DuplicateHandle(ffi::GetCurrentProcess(), self.raw(), ffi::GetCurrentProcess(), &mut h, 0, 0, ffi::DUPLICATE_SAME_ACCESS) } == 0 {
            return Err(SystemError::last());
        }
        Self::new(h)
    }

    /// For a process: it has ended.
    pub fn is_signaled(&self) -> bool {
        // SAFETY: one open handle.
        unsafe { ffi::WaitForMultipleObjects(1, &self.raw(), 0, 0) == ffi::WAIT_OBJECT_0 }
    }

    pub(crate) fn raw(&self) -> ffi::Raw {
        self.0.as_ptr()
    }
}

impl Drop for Handle {
    fn drop(&mut self) {
        // SAFETY: the handle is owned by this value and closed once.
        unsafe { ffi::CloseHandle(self.raw()) };
    }
}

/// An event that resets itself when one waiting thread has seen it.
#[derive(Debug)]
pub struct Event(Handle);

impl Event {
    pub fn new() -> Result<Self, SystemError> {
        // SAFETY: no security attributes and no name.
        Handle::new(unsafe { ffi::CreateEventW(null(), 0, 0, null()) }).map(Self)
    }

    /// `N` events. Either all are there or there is an error.
    pub fn several<const N: usize>() -> Result<[Option<Self>; N], SystemError> {
        let mut all = [const { None }; N];
        for place in &mut all {
            *place = Some(Self::new()?);
        }
        Ok(all)
    }

    pub fn from_handle(h: Handle) -> Self {
        Self(h)
    }

    pub fn set(&self) {
        // SAFETY: the handle is open. Failure means that it is no event, which its owner has checked.
        unsafe { ffi::SetEvent(self.0.raw()) };
    }

    pub fn handle(&self) -> &Handle {
        &self.0
    }

    /// For the service, which copies the handle out of this process.
    pub fn number(&self) -> u32 {
        self.0.raw() as usize as u32
    }

    /// For code in C. The event has to outlive the use.
    pub fn pointer(&self) -> *mut core::ffi::c_void {
        self.0.raw()
    }
}
