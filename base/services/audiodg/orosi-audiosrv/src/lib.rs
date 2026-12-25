// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The audio service: callers, limits, engine
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Linked into audiosrv.exe. A bad request must not end the service, so nothing here may panic.
#![no_std]
#![deny(unsafe_code)]

#[cfg(test)]
extern crate std;

pub mod desk;
#[cfg(all(windows, not(build_machine)))]
pub mod endpoints;
pub mod engine;
pub mod hub;
pub mod leave;
pub mod limits;
pub mod list;
pub mod programs;
pub mod queue;
#[cfg(all(windows, not(build_machine), feature = "link"))]
pub mod service;
pub mod sessions;
pub mod times;
pub mod wire;

/// Only for the library that audiosrv.exe links. The checks of the build make sure that neither is ever reached.
#[cfg(all(feature = "link", not(test)))]
#[allow(unsafe_code)]
mod link {
    struct NoHeap;

    // SAFETY: never hands out memory.
    unsafe impl core::alloc::GlobalAlloc for NoHeap {
        unsafe fn alloc(&self, _: core::alloc::Layout) -> *mut u8 {
            core::ptr::null_mut()
        }
        unsafe fn dealloc(&self, _: *mut u8, _: core::alloc::Layout) {}
    }

    #[global_allocator]
    static HEAP: NoHeap = NoHeap;

    #[panic_handler]
    fn panic(_: &core::panic::PanicInfo) -> ! {
        loop {
            core::hint::spin_loop();
        }
    }
}
