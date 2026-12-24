// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     A lock, and values that are made once
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use core::cell::UnsafeCell;
use core::mem::MaybeUninit;
use core::ops::{Deref, DerefMut};
use core::sync::atomic::{AtomicU8, Ordering};

#[cfg(all(windows, not(build_machine)))]
mod raw {
    use crate::ffi;
    use core::cell::UnsafeCell;
    use core::ptr::null_mut;

    pub struct Raw(UnsafeCell<ffi::Raw>);

    impl Raw {
        pub const fn new() -> Self {
            Self(UnsafeCell::new(null_mut()))
        }
        pub fn take(&self) {
            // SAFETY: a slim lock that lives as long as `self`; zero is its first state.
            unsafe { ffi::AcquireSRWLockExclusive(self.0.get()) }
        }
        pub fn free(&self) {
            // SAFETY: the guard that calls this has taken the lock on this thread.
            unsafe { ffi::ReleaseSRWLockExclusive(self.0.get()) }
        }
    }
}

/// For the tests on the build machine.
#[cfg(any(not(windows), build_machine))]
mod raw {
    use core::sync::atomic::{AtomicBool, Ordering};

    pub struct Raw(AtomicBool);

    impl Raw {
        pub const fn new() -> Self {
            Self(AtomicBool::new(false))
        }
        pub fn take(&self) {
            while self.0.swap(true, Ordering::Acquire) {
                core::hint::spin_loop();
            }
        }
        pub fn free(&self) {
            self.0.store(false, Ordering::Release);
        }
    }
}

/// Only for short work: nobody waits for anything else while holding it.
pub struct Lock<T> {
    raw: raw::Raw,
    value: UnsafeCell<T>,
}

// SAFETY: the value is only reached through the guard, and only one guard exists at a time.
unsafe impl<T: Send> Sync for Lock<T> {}
unsafe impl<T: Send> Send for Lock<T> {}

impl<T> Lock<T> {
    pub const fn new(value: T) -> Self {
        Self { raw: raw::Raw::new(), value: UnsafeCell::new(value) }
    }

    pub fn lock(&self) -> Guard<'_, T> {
        self.raw.take();
        Guard(self)
    }
}

pub struct Guard<'a, T>(&'a Lock<T>);

impl<T> Deref for Guard<'_, T> {
    type Target = T;
    fn deref(&self) -> &T {
        // SAFETY: the guard holds the lock.
        unsafe { &*self.0.value.get() }
    }
}

impl<T> DerefMut for Guard<'_, T> {
    fn deref_mut(&mut self) -> &mut T {
        // SAFETY: the guard holds the lock.
        unsafe { &mut *self.0.value.get() }
    }
}

impl<T> Drop for Guard<'_, T> {
    fn drop(&mut self) {
        self.0.raw.free();
    }
}

/// A value that is set once and then stays until the process ends.
pub struct Once<T> {
    state: AtomicU8,
    value: UnsafeCell<MaybeUninit<T>>,
}

// SAFETY: written once, before `state` says that it is there; after that only shared references exist.
unsafe impl<T: Send + Sync> Sync for Once<T> {}

impl<T> Default for Once<T> {
    fn default() -> Self {
        Self::new()
    }
}

impl<T> Once<T> {
    pub const fn new() -> Self {
        Self { state: AtomicU8::new(0), value: UnsafeCell::new(MaybeUninit::uninit()) }
    }

    /// The value comes back if there is one already.
    pub fn set(&self, value: T) -> Result<&T, T> {
        if self.state.compare_exchange(0, 1, Ordering::Acquire, Ordering::Relaxed).is_err() {
            return Err(value);
        }
        // SAFETY: only one thread ever gets here, and no reference exists before state 2.
        let r = unsafe { (*self.value.get()).write(value) };
        self.state.store(2, Ordering::Release);
        Ok(r)
    }

    pub fn get(&self) -> Option<&T> {
        // SAFETY: state 2 means that the value was written completely.
        (self.state.load(Ordering::Acquire) == 2).then(|| unsafe { (*self.value.get()).assume_init_ref() })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::thread;

    #[test]
    fn one_at_a_time() {
        static N: Lock<u64> = Lock::new(0);
        let t: std::vec::Vec<_> = (0..4).map(|_| thread::spawn(|| (0..10_000).for_each(|_| *N.lock() += 1))).collect();
        t.into_iter().for_each(|t| t.join().unwrap());
        assert_eq!(*N.lock(), 40_000);
    }

    #[test]
    fn once() {
        let o = Once::new();
        assert!(o.get().is_none());
        assert_eq!(o.set(5), Ok(&5));
        assert_eq!(o.set(6), Err(6));
        assert_eq!(o.get(), Some(&5));
    }
}
