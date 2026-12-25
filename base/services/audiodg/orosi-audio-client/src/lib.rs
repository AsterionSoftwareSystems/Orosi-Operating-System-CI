// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Playback of a program through the audio service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Linked into mmdevapi.dll, so it runs inside every program that plays. It must not end one, so nothing here may panic.
#![no_std]
#![deny(unsafe_code)]

#[cfg(test)]
extern crate std;

#[cfg(all(windows, not(build_machine), feature = "link"))]
pub mod boundary;
#[cfg(all(windows, not(build_machine), feature = "link"))]
pub mod mixer;
pub mod names;
pub mod notices;
pub mod playback;
#[cfg(all(windows, not(build_machine)))]
pub mod program;
pub mod recording;
#[cfg(all(windows, not(build_machine), feature = "link"))]
pub mod watch;

/// Only for the library that mmdevapi.dll links. The checks of the build make sure that neither is ever reached.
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
