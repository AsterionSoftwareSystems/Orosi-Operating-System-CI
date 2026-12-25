// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Shared memory
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Another process can change this memory at any time. So nobody gets a reference to it: everything is copied through
//! atomic loads and stores, and a place outside the mapping reads as zero and is not written.

use crate::ffi;
use crate::handle::{Handle, SystemError};
use crate::child::ONLY_SYSTEM;
use crate::text::Descriptor;
use core::ptr::{null, NonNull};
use core::sync::atomic::{AtomicU32, AtomicU64, AtomicU8, Ordering};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Access {
    Read,
    Write,
}

/// A new section of zeros that only the system account can open. Others get it through a handle that they are given.
pub fn section(bytes: usize) -> Result<Handle, SystemError> {
    let access = Descriptor::new(ONLY_SYSTEM)?;
    let b = bytes as u64;
    // SAFETY: the attributes are valid during the call; no file and no name.
    Handle::new(unsafe { ffi::CreateFileMappingW(-1isize as ffi::Raw, &access.attributes(false), ffi::PAGE_READWRITE, (b >> 32) as u32, b as u32, null()) })
}

#[derive(Debug)]
pub struct Shared {
    base: NonNull<u8>,
    bytes: usize,
    access: Access,
}

// SAFETY: the memory stays mapped as long as the value lives, and every access is atomic.
unsafe impl Send for Shared {}
unsafe impl Sync for Shared {}

impl Shared {
    /// Maps the first `bytes` of a section. Fails if the section is smaller.
    pub fn map(section: &Handle, bytes: usize, access: Access) -> Result<Self, SystemError> {
        let rights = match access { Access::Read => ffi::FILE_MAP_READ, Access::Write => ffi::FILE_MAP_READ | ffi::FILE_MAP_WRITE };
        // SAFETY: the system picks the address and checks handle, rights and size.
        let p = unsafe { ffi::MapViewOfFile(section.raw(), rights, 0, 0, bytes) };
        match NonNull::new(p.cast()) {
            Some(base) if bytes != 0 => Ok(Self { base, bytes, access }),
            _ => Err(SystemError::last()),
        }
    }

    pub fn bytes(&self) -> usize {
        self.bytes
    }

    /// Address of `T` at `at`, if it lies inside and is aligned.
    fn place<T>(&self, at: usize) -> Option<&T> {
        let end = at.checked_add(size_of::<T>())?;
        if end > self.bytes || at % align_of::<T>() != 0 {
            return None;
        }
        // SAFETY: inside the mapping and aligned, because the mapping starts at a page. `T` is only ever an atomic type here.
        Some(unsafe { &*self.base.as_ptr().add(at).cast::<T>() })
    }

    pub fn load32(&self, at: usize) -> u32 {
        self.place::<AtomicU32>(at).map_or(0, |v| v.load(Ordering::Acquire))
    }

    pub fn store32(&self, at: usize, v: u32) {
        if self.access == Access::Write {
            if let Some(p) = self.place::<AtomicU32>(at) {
                p.store(v, Ordering::Release);
            }
        }
    }

    /// For counters that only grow.
    #[cfg(target_pointer_width = "64")]
    pub fn load64(&self, at: usize) -> u64 {
        self.place::<AtomicU64>(at).map_or(0, |v| v.load(Ordering::Acquire))
    }

    /// For counters that only grow. A 64-bit atomic load may write on this processor, which a read-only mapping does not
    /// allow. So the halves are read one by one: if the upper half has changed meanwhile, it changed just now.
    #[cfg(target_pointer_width = "32")]
    pub fn load64(&self, at: usize) -> u64 {
        let (high, low) = (self.load32(at + 4), self.load32(at));
        let again = self.load32(at + 4);
        let low = if high == again { low } else { self.load32(at) };
        u64::from(again) << 32 | u64::from(low)
    }

    pub fn store64(&self, at: usize, v: u64) {
        if self.access == Access::Write {
            if let Some(p) = self.place::<AtomicU64>(at) {
                p.store(v, Ordering::Release);
            }
        }
    }

    /// Copies out. What lies outside becomes zero.
    pub fn read(&self, at: usize, to: &mut [u8]) {
        let whole = if at % 4 == 0 { to.len() / 4 * 4 } else { 0 };
        let Some((words, rest)) = to.split_at_mut_checked(whole) else { return };
        for (i, d) in words.chunks_exact_mut(4).enumerate() {
            let v = self.place::<AtomicU32>(at.saturating_add(i * 4)).map_or(0, |v| v.load(Ordering::Relaxed));
            d.copy_from_slice(&v.to_le_bytes());
        }
        let at = at.saturating_add(whole);
        for (i, d) in rest.iter_mut().enumerate() {
            *d = self.place::<AtomicU8>(at.saturating_add(i)).map_or(0, |v| v.load(Ordering::Relaxed));
        }
    }

    pub fn write(&self, at: usize, from: &[u8]) {
        if self.access != Access::Write {
            return;
        }
        let (words, rest) = from.split_at(if at % 4 == 0 { from.len() / 4 * 4 } else { 0 });
        for (i, s) in words.chunks_exact(4).enumerate() {
            if let (Some(p), Ok(s)) = (self.place::<AtomicU32>(at.saturating_add(i * 4)), s.try_into()) {
                p.store(u32::from_le_bytes(s), Ordering::Relaxed);
            }
        }
        let at = at.saturating_add(words.len());
        for (i, b) in rest.iter().enumerate() {
            if let Some(p) = self.place::<AtomicU8>(at.saturating_add(i)) {
                p.store(*b, Ordering::Relaxed);
            }
        }
    }
}

impl Drop for Shared {
    fn drop(&mut self) {
        // SAFETY: `base` came from MapViewOfFile, and no borrow of the memory outlives this value.
        unsafe { ffi::UnmapViewOfFile(self.base.as_ptr().cast()) };
    }
}
