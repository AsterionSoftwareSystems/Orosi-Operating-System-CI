// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The program's side of a recording
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use core::num::NonZeroU32;
use orosi_audio_proto::counter::Reader;

/// The two sections of a recording, as the program sees them.
pub trait Pages {
    /// The stream is neither broken nor over.
    fn playable(&self) -> bool;
    /// Frames that the engine has written.
    fn written(&self) -> u64;
    /// Frames that the engine has dropped, because there was no room for them.
    fn lost(&self) -> u64;
    /// Copies samples out of the ring. They do not cross its end.
    fn fetch(&self, offset: usize, samples: &mut [u8]);
    fn publish(&mut self, read: u64);
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Got {
    pub frames: u32,
    /// Frames that are missing after these.
    pub lost: u64,
    /// The device or the service is gone.
    pub over: bool,
    /// Nothing has come for a while: ask the service whether it is still there, with `Stream::look`. True once in `QUIET`.
    pub quiet: bool,
}

/// Milliseconds.
const QUIET: u64 = 1000;

pub struct Recording<P> {
    pages: P,
    frame_bytes: usize,
    reader: Reader,
    over: bool,
    lost: u64,
    /// when the last sound came, or the last question was asked
    sign: u64,
}

impl<P: Pages> Recording<P> {
    pub fn new(pages: P, capacity: NonZeroU32, frame_bytes: u32) -> Self {
        Self { pages, frame_bytes: frame_bytes as usize, reader: Reader::new(capacity), over: false, lost: 0, sign: 0 }
    }

    pub fn lose(&mut self) {
        self.over = true;
    }

    pub fn is_over(&self) -> bool {
        self.over || !self.pages.playable()
    }

    /// Before the stream starts: what is left from the last time is not heard any more.
    pub fn begin(&mut self, now: u64) {
        let written = self.pages.written();
        if self.reader.skip_to(written).is_err() {
            self.lose();
            return;
        }
        self.pages.publish(written);
        (self.lost, self.sign) = (self.pages.lost(), now);
    }

    /// Fills `out` as far as there is sound.
    pub fn read(&mut self, out: &mut [u8], now: u64) -> Got {
        // read before the counter: a gap that is seen here lies behind everything that the counter shows
        let lost = self.pages.lost();
        let want = out.len().checked_div(self.frame_bytes).and_then(|n| u32::try_from(n).ok()).unwrap_or(0);
        if self.is_over() {
            return Got { over: true, ..Got::default() };
        }
        let Ok(span) = self.reader.take(self.pages.written(), want) else {
            self.lose();
            return Got { over: true, ..Got::default() };
        };
        let frames = span.first.saturating_add(span.second);
        let bytes = |n: u32| (n as usize).saturating_mul(self.frame_bytes);
        if let Some((first, second)) = out.get_mut(..bytes(frames)).and_then(|o| o.split_at_mut_checked(bytes(span.first))) {
            self.pages.fetch(bytes(span.start), first);
            self.pages.fetch(0, second);
        }
        // the engine may use the room only after the samples have been copied
        self.pages.publish(self.reader.position());
        let mut got = Got { frames, ..Got::default() };
        if frames < want {
            got.lost = lost.saturating_sub(self.lost);
            self.lost = self.lost.max(lost);
        }
        if frames > 0 {
            self.sign = now;
        } else if now.saturating_sub(self.sign) >= QUIET {
            (self.sign, got.quiet) = (now, true);
        }
        got
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::cell::Cell;
    use std::vec::Vec;

    #[derive(Default)]
    struct Fake {
        gone: bool,
        written: Cell<u64>,
        lost: u64,
        ring: Vec<u8>,
        read: u64,
    }

    impl Pages for Fake {
        fn playable(&self) -> bool {
            !self.gone
        }
        fn written(&self) -> u64 {
            self.written.get()
        }
        fn lost(&self) -> u64 {
            self.lost
        }
        fn fetch(&self, offset: usize, samples: &mut [u8]) {
            samples.copy_from_slice(&self.ring[offset..offset + samples.len()]);
        }
        fn publish(&mut self, read: u64) {
            self.read = read;
        }
    }

    const CAPACITY: u32 = 100;

    fn recording() -> Recording<Fake> {
        Recording::new(Fake { ring: std::vec![0; CAPACITY as usize * 2], ..Fake::default() }, NonZeroU32::new(CAPACITY).unwrap(), 2)
    }

    /// The engine writes frames that count up.
    fn play(r: &mut Recording<Fake>, frames: u64) {
        for _ in 0..frames {
            let n = r.pages.written.get();
            let at = (n % u64::from(CAPACITY)) as usize * 2;
            r.pages.ring[at..at + 2].copy_from_slice(&(n as u16).to_le_bytes());
            r.pages.written.set(n + 1);
        }
    }

    fn take(r: &mut Recording<Fake>, frames: usize) -> (Vec<u16>, Got) {
        let mut out = std::vec![0xEE; frames * 2];
        let got = r.read(&mut out, 0);
        assert!(out[got.frames as usize * 2..].iter().all(|v| *v == 0xEE), "nothing beyond what it says");
        (out.chunks(2).take(got.frames as usize).map(|v| u16::from_le_bytes([v[0], v[1]])).collect(), got)
    }

    #[test]
    fn frames_come_in_order_across_the_end() {
        let mut r = recording();
        let mut next = 0;
        for n in [30, 70, 100, 1, 0, 99, 55, 60] {
            play(&mut r, n);
            let (v, got) = take(&mut r, 100);
            assert_eq!(v, (next..next + n as u16).collect::<Vec<_>>());
            next += n as u16;
            assert_eq!((got.over, r.pages.read), (false, u64::from(next)));
        }
        play(&mut r, 50);
        assert_eq!(take(&mut r, 20).0.len(), 20);
        assert_eq!(take(&mut r, 100).0.len(), 30);
    }

    #[test]
    fn a_gap_is_told_after_the_sound_before_it() {
        let mut r = recording();
        play(&mut r, 100);
        r.pages.lost = 40;
        assert_eq!(take(&mut r, 60).1, Got { frames: 60, ..Got::default() });
        assert_eq!(take(&mut r, 60).1, Got { frames: 40, lost: 40, ..Got::default() });
        assert_eq!(take(&mut r, 60).1, Got::default(), "once");
    }

    #[test]
    fn a_wrong_counter_or_a_lost_device_ends_it() {
        for bad in [101, u64::MAX] {
            let mut r = recording();
            r.pages.written.set(bad);
            assert!(take(&mut r, 10).1.over && r.is_over() && r.pages.read == 0);
        }
        let mut r = recording();
        play(&mut r, 10);
        r.pages.gone = true;
        assert!(take(&mut r, 10).1.over);
    }

    #[test]
    fn a_new_start_drops_what_was_left() {
        let mut r = recording();
        play(&mut r, 80);
        r.pages.lost = 7;
        r.begin(5);
        assert_eq!((take(&mut r, 100).1, r.pages.read), (Got::default(), 80));
        play(&mut r, 3);
        assert_eq!(take(&mut r, 100).0, [80, 81, 82]);
    }

    #[test]
    fn a_quiet_recording_asks_once_in_a_while() {
        let mut r = recording();
        r.begin(10_000);
        let asked = (10_000..13_500).step_by(5).filter(|now| r.read(&mut [0; 20], *now).quiet).count();
        assert_eq!(asked, 3);
        play(&mut r, 1);
        assert!(!r.read(&mut [0; 20], 20_000).quiet);
        // a place for no frame at all
        assert_eq!(r.read(&mut [0; 1], 20_001).frames, 0);
    }
}
