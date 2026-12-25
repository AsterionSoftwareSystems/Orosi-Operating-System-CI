// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     A program records what an endpoint plays (loopback)
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! The recorded sound is the finished mix before the volume of the device. The program converts it if it wants another
//! format. Sound that the program has not read yet is never overwritten: what does not fit is dropped and counted.

use crate::stream::{Port, State, Status};
use alloc::vec::Vec;
use core::num::NonZeroU32;
use orosi_audio_dsp::format::encode;
use orosi_audio_dsp::{zeroed, Refused};
use orosi_audio_proto::format::Format;

pub struct Tap<P> {
    port: P,
    format: Format,
    state: State,
    capacity: NonZeroU32,
    written: u64,
    read: u64,
    /// `written` at the last reset
    base: u64,
    lost: u64,
    raw: Vec<u8>,
}

impl<P: Port> Tap<P> {
    /// The rate and channels are those of the device; the samples may have another type.
    pub fn new(port: P, format: Format, capacity: NonZeroU32, device: Format, period: u32) -> Result<Self, Refused> {
        if (format.rate(), format.channels()) != (device.rate(), device.channels()) || capacity.get() < period {
            return Err(Refused::Unsupported);
        }
        let raw = zeroed(period as usize * format.frame_bytes() as usize)?;
        Ok(Self { port, format, state: State::Stopped, capacity, written: 0, read: 0, base: 0, lost: 0, raw })
    }

    /// Memory this recording holds in the engine.
    pub fn bytes(&self) -> usize {
        size_of::<Self>() + self.raw.capacity()
    }

    pub fn state(&self) -> State {
        self.state
    }

    pub fn port(&mut self) -> &mut P {
        &mut self.port
    }

    pub fn start(&mut self) -> bool {
        let ok = self.state == State::Stopped;
        if ok {
            self.state = State::Running;
        }
        ok
    }

    pub fn stop(&mut self) -> bool {
        let ok = self.state == State::Running;
        if ok {
            self.state = State::Stopped;
        }
        ok
    }

    /// Sets the position back to 0. Only for a stopped recording. The program itself skips what it has not read.
    pub fn reset(&mut self) -> bool {
        if self.state != State::Stopped {
            return false;
        }
        (self.base, self.lost) = (self.written, 0);
        self.publish(0);
        true
    }

    /// `mix` is one period of the finished mix, and `time` the performance counter that belongs to it.
    pub fn period(&mut self, mix: &[f32], time: u64) {
        if self.state != State::Running {
            return;
        }
        let read = self.port.written();
        // it cannot have read more than there was, and it cannot go back
        if read > self.written || read < self.read {
            self.state = State::Faulted;
            self.publish(time);
            self.port.signal();
            return;
        }
        self.read = read;
        let frame = self.format.frame_bytes() as usize;
        let capacity = u64::from(self.capacity.get());
        let bytes = (encode(self.format.sample(), mix, &mut self.raw) / self.format.channels()).saturating_mul(frame);
        let frames = (bytes / frame.max(1)) as u64;
        // a counter that is too far behind leaves no room
        let room = capacity.saturating_sub(self.written.saturating_sub(read));
        if frames <= room {
            let at = (self.written % capacity) as usize;
            let to_end = (capacity as usize).saturating_sub(at).saturating_mul(frame);
            if let Some((first, second)) = self.raw.get(..bytes).and_then(|r| r.split_at_checked(bytes.min(to_end))) {
                self.port.store(at.saturating_mul(frame), first);
                if !second.is_empty() {
                    self.port.store(0, second);
                }
            }
            self.written = self.written.saturating_add(frames);
        } else {
            self.lost = self.lost.saturating_add(frames);
        }
        self.publish(time);
        self.port.signal();
    }

    fn publish(&mut self, time: u64) {
        let heard = self.written.saturating_sub(self.base).saturating_add(self.lost);
        self.port.publish(Status { consumed: self.written, heard, time, lost: self.lost, faulted: self.state == State::Faulted });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[derive(Default)]
    struct Program {
        ring: Vec<u8>,
        read: u64,
        status: Status,
        signals: u32,
    }

    impl Port for Program {
        fn written(&mut self) -> u64 {
            self.read
        }
        fn copy(&mut self, _: usize, _: &mut [u8]) {
            unreachable!("a recording takes nothing from the program")
        }
        fn store(&mut self, offset: usize, samples: &[u8]) {
            self.ring[offset..offset + samples.len()].copy_from_slice(samples);
        }
        fn publish(&mut self, status: Status) {
            self.status = status;
        }
        fn signal(&mut self) {
            self.signals += 1;
        }
    }

    fn format(rate: u32, channels: u16, float: bool) -> Format {
        let block = channels * if float { 4 } else { 2 };
        let mut b = Vec::new();
        b.extend(if float { 3u16 } else { 1 }.to_le_bytes());
        b.extend(channels.to_le_bytes());
        b.extend(rate.to_le_bytes());
        b.extend((rate * u32::from(block)).to_le_bytes());
        b.extend(block.to_le_bytes());
        b.extend((block / channels * 8).to_le_bytes());
        Format::parse(&b).unwrap()
    }

    const PERIOD: u32 = 480;

    fn tap(capacity: u32) -> Tap<Program> {
        let f = format(48_000, 2, true);
        let port = Program { ring: std::vec![0; capacity as usize * 8], ..Default::default() };
        let mut t = Tap::new(port, f, NonZeroU32::new(capacity).unwrap(), format(48_000, 2, false), PERIOD).unwrap();
        assert!(t.start());
        t
    }

    /// Frames count up, so that a missing or doubled one shows.
    fn mix(from: u32) -> Vec<f32> {
        (from..from + PERIOD).flat_map(|v| [v as f32 / 65_536.0; 2]).collect()
    }

    fn take(p: &mut Program, frames: usize) -> Vec<u32> {
        let all = p.ring.len() / 8;
        (0..frames)
            .map(|_| {
                let at = (p.read % all as u64) as usize * 8;
                p.read += 1;
                (f32::from_le_bytes(p.ring[at..at + 4].try_into().unwrap()) * 65_536.0) as u32
            })
            .collect()
    }

    #[test]
    fn everything_arrives_across_the_end_of_the_ring() {
        let mut t = tap(1100);
        for n in 0..40 {
            t.period(&mix(n * PERIOD), u64::from(n) + 5);
            assert_eq!(t.port.status, Status { consumed: u64::from(n + 1) * 480, heard: u64::from(n + 1) * 480, time: u64::from(n) + 5, lost: 0, faulted: false });
            assert_eq!(take(t.port(), 480), (n * PERIOD..(n + 1) * PERIOD).collect::<Vec<_>>());
        }
        assert_eq!(t.port.signals, 40);
    }

    #[test]
    fn a_slow_program_loses_the_new_sound_and_keeps_the_old() {
        let mut t = tap(960);
        for n in 0..5 {
            t.period(&mix(n * PERIOD), 0);
        }
        assert_eq!((t.port.status.consumed, t.port.status.lost, t.port.status.heard), (960, 1440, 2400));
        assert_eq!(take(t.port(), 960), (0..960).collect::<Vec<_>>());
        t.period(&mix(5 * PERIOD), 0);
        assert_eq!(take(t.port(), 480), (2400..2880).collect::<Vec<_>>());
    }

    #[test]
    fn an_impossible_counter_ends_only_the_recording() {
        for bad in [481, u64::MAX] {
            let mut t = tap(960);
            t.period(&mix(0), 0);
            t.port.read = bad;
            t.period(&mix(0), 0);
            assert!(t.port.status.faulted && t.state() == State::Faulted && t.port.signals == 2);
            t.period(&mix(0), 0);
            assert_eq!((t.port.signals, t.start(), t.stop(), t.reset()), (2, false, false, false));
        }
        let mut t = tap(960);
        t.period(&mix(0), 0);
        t.port.read = 480;
        t.period(&mix(0), 0);
        t.port.read = 479;
        t.period(&mix(0), 0);
        assert_eq!(t.state(), State::Faulted, "a counter that goes back");
    }

    #[test]
    fn start_stop_and_reset() {
        let mut t = tap(960);
        assert!(!t.start() && !t.reset(), "not while it runs");
        t.period(&mix(0), 0);
        assert!(t.stop() && !t.stop());
        t.period(&mix(0), 0);
        assert_eq!((t.port.status.consumed, t.port.signals), (480, 1), "nothing while it is stopped");
        assert!(t.reset());
        assert_eq!((t.port.status.consumed, t.port.status.heard), (480, 0));
        t.port.read = 480;
        assert!(t.start());
        t.period(&mix(PERIOD), 0);
        assert_eq!((t.port.status.consumed, t.port.status.heard), (960, 480));
        assert_eq!(take(t.port(), 480), (480..960).collect::<Vec<_>>());
    }

    #[test]
    fn formats() {
        let new = |f, capacity| Tap::new(Program::default(), f, NonZeroU32::new(capacity).unwrap(), format(48_000, 2, false), PERIOD).err();
        assert_eq!(new(format(48_000, 2, false), 480), None);
        for (f, capacity) in [(format(44_100, 2, true), 480), (format(48_000, 1, true), 480), (format(48_000, 2, true), 479)] {
            assert_eq!(new(f, capacity), Some(Refused::Unsupported));
        }
    }
}
