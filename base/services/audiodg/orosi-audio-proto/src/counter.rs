// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Checks for the counters that two processes share
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Counters are 64 bits wide and only grow, so they do not wrap in practice. Each side keeps its own counter privately,
//! reads the other one once, and checks it before anything is touched.

use core::num::NonZeroU32;

/// The other side wrote a value that cannot be right. Only this stream stops.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Fault;

/// Where a run of frames lies in the ring: one part, or two when it goes past the end. In frames.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Span {
    pub start: u32,
    pub first: u32,
    /// These frames follow at the start of the ring.
    pub second: u32,
}

/// `start` is below the capacity.
fn span(capacity: NonZeroU32, start: u32, frames: u32) -> Span {
    let frames = frames.min(capacity.get());
    let first = frames.min(capacity.get().saturating_sub(start));
    Span { start, first, second: frames - first }
}

/// The place in the ring after `frames`, at most a whole round, without the division that 32-bit processors lack.
fn after(capacity: NonZeroU32, at: u32, frames: u32) -> u32 {
    let left = capacity.get().saturating_sub(at);
    if frames < left { at.saturating_add(frames) } else { frames - left }
}

/// The side that takes frames out: the engine for playback.
#[derive(Clone, Debug)]
pub struct Reader {
    capacity: NonZeroU32,
    read: u64,
    /// place of `read` in the ring
    at: u32,
}

impl Reader {
    pub fn new(capacity: NonZeroU32) -> Self {
        Self { capacity, read: 0, at: 0 }
    }

    pub fn position(&self) -> u64 {
        self.read
    }

    /// Frames ready, from the writer's counter.
    pub fn ready(&self, written: u64) -> Result<u32, Fault> {
        match written.checked_sub(self.read) {
            Some(n) if n <= u64::from(self.capacity.get()) => Ok(n as u32),
            _ => Err(Fault),
        }
    }

    /// Takes up to `frames` of the frames that `ready` has confirmed.
    pub fn take(&mut self, written: u64, frames: u32) -> Result<Span, Fault> {
        let n = self.ready(written)?.min(frames);
        let s = span(self.capacity, self.at, n);
        self.read = self.read.checked_add(u64::from(n)).ok_or(Fault)?;
        self.at = after(self.capacity, self.at, n);
        Ok(s)
    }

    /// Drops everything that has been written, for a reset.
    pub fn skip_to(&mut self, written: u64) -> Result<(), Fault> {
        let n = self.ready(written)?;
        (self.read, self.at) = (written, after(self.capacity, self.at, n));
        Ok(())
    }
}

/// The side that puts frames in: the program for playback, the engine for capture.
#[derive(Clone, Debug)]
pub struct Writer {
    capacity: NonZeroU32,
    written: u64,
    /// place of `written` in the ring
    at: u32,
}

impl Writer {
    pub fn new(capacity: NonZeroU32) -> Self {
        Self { capacity, written: 0, at: 0 }
    }

    pub fn position(&self) -> u64 {
        self.written
    }

    /// Frames not yet read, from the reader's counter.
    pub fn padding(&self, read: u64) -> Result<u32, Fault> {
        match self.written.checked_sub(read) {
            Some(n) if n <= u64::from(self.capacity.get()) => Ok(n as u32),
            _ => Err(Fault),
        }
    }

    /// Room for exactly `frames`, or `None` if there is less.
    pub fn reserve(&self, read: u64, frames: u32) -> Result<Option<Span>, Fault> {
        let free = self.capacity.get() - self.padding(read)?;
        Ok((frames <= free).then(|| span(self.capacity, self.at, frames)))
    }

    pub fn commit(&mut self, frames: u32) -> Result<u64, Fault> {
        if frames > self.capacity.get() {
            return Err(Fault);
        }
        self.at = after(self.capacity, self.at, frames);
        self.written = self.written.checked_add(u64::from(frames)).ok_or(Fault)?;
        Ok(self.written)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const CAP: NonZeroU32 = NonZeroU32::new(100).unwrap();

    #[test]
    fn frames_go_round_the_end() {
        let (mut r, mut w) = (Reader::new(CAP), Writer::new(CAP));
        assert_eq!(w.reserve(0, 70), Ok(Some(Span { start: 0, first: 70, second: 0 })));
        assert_eq!(w.commit(70), Ok(70));
        assert_eq!(r.take(70, 500), Ok(Span { start: 0, first: 70, second: 0 }));
        assert_eq!(w.reserve(r.position(), 100), Ok(Some(Span { start: 70, first: 30, second: 70 })));
        assert_eq!(w.commit(100), Ok(170));
        assert_eq!(w.reserve(r.position(), 1), Ok(None));
        assert_eq!(r.take(170, 40), Ok(Span { start: 70, first: 30, second: 10 }));
        assert_eq!(w.padding(r.position()), Ok(60));
    }

    #[test]
    fn places_stay_right_for_a_long_time() {
        let (mut r, mut w) = (Reader::new(CAP), Writer::new(CAP));
        for i in 0..10_000u32 {
            let n = i * 7 % 101;
            assert_eq!(w.reserve(r.position(), n).unwrap().unwrap().start, (w.position() % 100) as u32);
            w.commit(n).unwrap();
            if i % 3 == 0 {
                r.skip_to(w.position()).unwrap();
            }
            assert_eq!(r.take(w.position(), 100).unwrap().start, ((w.position() - if i % 3 == 0 { 0 } else { u64::from(n) }) % 100) as u32);
        }
        assert_eq!(w.commit(101), Err(Fault));
    }

    #[test]
    fn a_wrong_counter_is_a_fault_and_changes_nothing() {
        let mut r = Reader::new(CAP);
        r.take(50, 50).unwrap();
        for bad in [0, 49, 151, u64::MAX, u64::MAX - 1, 1 << 63] {
            assert_eq!(r.take(bad, 10), Err(Fault), "{bad}");
            assert_eq!(r.skip_to(bad), Err(Fault), "{bad}");
        }
        assert_eq!(r.position(), 50);
        assert_eq!(r.ready(150), Ok(100));
    }

    #[test]
    fn the_end_of_the_number_range_does_not_wrap() {
        let mut r = Reader { capacity: CAP, read: u64::MAX - 5, at: 10 };
        assert_eq!(r.ready(3), Err(Fault));
        assert_eq!(r.take(u64::MAX, 100).map(|s| s.first + s.second), Ok(5));
        let mut w = Writer { capacity: CAP, written: u64::MAX - 5, at: 10 };
        assert_eq!(w.commit(6), Err(Fault));
    }

    #[test]
    fn a_program_checks_the_engine_the_same_way() {
        let mut w = Writer::new(CAP);
        w.commit(30).unwrap();
        assert_eq!(w.padding(31), Err(Fault));
        assert_eq!(w.reserve(31, 1), Err(Fault));
    }

    #[test]
    fn reset_drops_what_is_waiting() {
        let mut r = Reader::new(CAP);
        r.skip_to(80).unwrap();
        assert_eq!(r.ready(80), Ok(0));
        assert_eq!(r.take(90, 100), Ok(Span { start: 80, first: 10, second: 0 }));
    }
}
