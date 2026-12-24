// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     A queue between two threads that neither of them can block
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! One thread puts in, one takes out. Neither waits, takes a lock or allocates after the queue has been made.

use alloc::boxed::Box;
use alloc::sync::Arc;
use alloc::vec::Vec;
use core::cell::UnsafeCell;
use core::sync::atomic::{AtomicUsize, Ordering};

struct Ring<T> {
    slots: Box<[UnsafeCell<Option<T>>]>,
    /// how many were put in and taken out; both only grow and may wrap
    put: AtomicUsize,
    taken: AtomicUsize,
}

// SAFETY: a slot is touched by the sender only while `put - taken` says it is free, and by the receiver only while it is
// filled. The counters are published with Release and read with Acquire, so the content is complete when the other side sees it.
unsafe impl<T: Send> Sync for Ring<T> {}

pub struct Sender<T>(Arc<Ring<T>>);
pub struct Receiver<T>(Arc<Ring<T>>);

/// Room for `room` values, rounded up to a power of two. `None` if there is no memory.
pub fn queue<T: Send>(room: usize) -> Option<(Sender<T>, Receiver<T>)> {
    let room = room.max(1).checked_next_power_of_two()?;
    let mut slots = Vec::new();
    slots.try_reserve_exact(room).ok()?;
    slots.resize_with(room, || UnsafeCell::new(None));
    let r = Arc::new(Ring { slots: slots.into_boxed_slice(), put: AtomicUsize::new(0), taken: AtomicUsize::new(0) });
    Some((Sender(r.clone()), Receiver(r)))
}

impl<T: Send> Sender<T> {
    /// Gives the value back if the queue is full.
    pub fn put(&mut self, v: T) -> Result<(), T> {
        let r = &*self.0;
        let at = r.put.load(Ordering::Relaxed);
        if at.wrapping_sub(r.taken.load(Ordering::Acquire)) >= r.slots.len() {
            return Err(v);
        }
        let Some(slot) = r.slots.get(at & (r.slots.len() - 1)) else { return Err(v) };
        // SAFETY: the slot is free, and only this one sender fills slots (`&mut self`, no Clone).
        unsafe { *slot.get() = Some(v) };
        r.put.store(at.wrapping_add(1), Ordering::Release);
        Ok(())
    }
}

impl<T: Send> Receiver<T> {
    pub fn take(&mut self) -> Option<T> {
        let r = &*self.0;
        let at = r.taken.load(Ordering::Relaxed);
        if at == r.put.load(Ordering::Acquire) {
            return None;
        }
        // SAFETY: the slot is filled, and only this one receiver empties slots (`&mut self`, no Clone).
        let v = unsafe { (*r.slots.get(at & (r.slots.len() - 1))?.get()).take() };
        r.taken.store(at.wrapping_add(1), Ordering::Release);
        v
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn order_and_limit() {
        let (mut s, mut r) = queue(3).unwrap();
        for i in 0..4 {
            assert_eq!(s.put(i), Ok(()));
        }
        assert_eq!(s.put(9), Err(9));
        for i in 0..4 {
            assert_eq!(r.take(), Some(i));
        }
        assert_eq!(r.take(), None);
        assert_eq!(s.put(5), Ok(()));
        assert_eq!(r.take(), Some(5));
    }

    #[test]
    fn counters_may_wrap() {
        let (mut s, mut r) = queue(2).unwrap();
        s.0.put.store(usize::MAX, Ordering::Relaxed);
        s.0.taken.store(usize::MAX, Ordering::Relaxed);
        for i in 0..10 {
            assert_eq!(s.put(i), Ok(()));
            assert_eq!(s.put(i + 100), Ok(()));
            assert_eq!(s.put(0), Err(0));
            assert_eq!((r.take(), r.take(), r.take()), (Some(i), Some(i + 100), None));
        }
    }

    #[test]
    fn what_is_left_is_dropped() {
        let v = Arc::new(());
        let (mut s, r) = queue(4).unwrap();
        s.put(v.clone()).unwrap();
        s.put(v.clone()).unwrap();
        drop((s, r));
        assert_eq!(Arc::strong_count(&v), 1);
    }

    #[test]
    fn two_threads() {
        const N: u64 = 1_000_000;
        let (mut s, mut r) = queue(8).unwrap();
        let t = std::thread::spawn(move || {
            for i in 0..N {
                let mut v = Box::new(i);
                while let Err(back) = s.put(v) {
                    v = back;
                    std::hint::spin_loop();
                }
            }
        });
        for i in 0..N {
            let v = loop {
                if let Some(v) = r.take() { break v; }
                std::hint::spin_loop();
            };
            assert_eq!(*v, i);
        }
        t.join().unwrap();
    }
}
