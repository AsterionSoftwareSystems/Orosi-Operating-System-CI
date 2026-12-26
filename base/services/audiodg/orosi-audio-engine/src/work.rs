// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     How much time the mixing of a stream takes
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Work is counted in units, about one multiplication and addition of the rate converter. The number of units of a stream
//! follows from its format alone. The engine measures once how many units this computer does in half a period.

#[cfg(feature = "heap")]
use crate::mixer::Mixer;
#[cfg(feature = "heap")]
use crate::stream::{Port, Status, Stream};
#[cfg(feature = "heap")]
use alloc::boxed::Box;
#[cfg(feature = "heap")]
use alloc::vec::Vec;
#[cfg(feature = "heap")]
use core::num::NonZeroU32;
#[cfg(feature = "heap")]
use orosi_audio_dsp::Refused;
use orosi_audio_proto::format::Format;
#[cfg(feature = "heap")]
use orosi_audio_proto::message::StreamId;

// Measured: 0.105 ns for a unit on a Ryzen 7 5700G, within a fifth for formats from 8 kHz mono to 384 kHz with 8 channels.
const INPUT_SAMPLE: u64 = 35;
const OUTPUT_SAMPLE: u64 = 5;
const STREAM: u64 = 2000;

/// Frames of the stream for one period of the device, or up to one more for each thousand frames of the period. The service
/// has no division of 64-bit numbers on 32-bit processors, and the product of period and rate does not fit into 32 bits.
fn input_frames(from: u32, to: u32, period: u32) -> u32 {
    let thousandths = from.saturating_mul(1000).div_ceil(to.max(1));
    period.saturating_mul(thousandths).div_ceil(1000)
}

/// Units for one period of this stream.
pub fn units(format: Format, device: Format, period: u32) -> u64 {
    let (from, to, channels) = (format.rate(), device.rate().max(1), format.channels() as u64);
    let input = u64::from(input_frames(from, to, period)).saturating_mul(channels);
    let period = u64::from(period);
    // each output frame needs its own weights, which costs as much as two channels
    let converter = if from == to { 0 } else { orosi_audio_dsp::resample::most_taps(format.rate(), device.rate()).saturating_mul(period).saturating_mul(channels + 2) };
    let output = period.saturating_mul(device.channels() as u64);
    [input.saturating_mul(INPUT_SAMPLE), output.saturating_mul(OUTPUT_SAMPLE), converter].into_iter().fold(STREAM, u64::saturating_add)
}

/// What programs use every day: up to two channels and 48 kHz.
pub fn is_ordinary(format: Format) -> bool {
    format.channels() <= 2 && format.rate() <= 48_000
}

/// A device can always play this much, even if the measurement was disturbed: 16 streams of CD quality.
pub fn least(device: Format, period: u32) -> u64 {
    units(reference(if device.rate() == 44_100 { 48_000 } else { 44_100 }, 2).unwrap_or(device), device, period).saturating_mul(16)
}

/// 32-bit float with this rate and up to 8 channels.
fn reference(rate: u32, channels: u16) -> Option<Format> {
    let mut b = [0; 16];
    let block = channels.checked_mul(4)?;
    let fields: [(usize, &[u8]); 6] = [
        (0, &3u16.to_le_bytes()),
        (2, &channels.to_le_bytes()),
        (4, &rate.to_le_bytes()),
        (8, &rate.checked_mul(block.into())?.to_le_bytes()),
        (12, &block.to_le_bytes()),
        (14, &32u16.to_le_bytes()),
    ];
    for (at, v) in fields {
        b.get_mut(at..at + v.len())?.copy_from_slice(v);
    }
    Format::parse(&b).ok()
}

#[cfg(feature = "heap")]
/// A program that always has sound ready.
struct Ready {
    frame: usize,
    written: u64,
    sound: Vec<u8>,
}

#[cfg(feature = "heap")]
const RING: NonZeroU32 = NonZeroU32::new(48_000).unwrap();

#[cfg(feature = "heap")]
impl Port for Ready {
    fn written(&mut self) -> u64 {
        self.written
    }
    fn copy(&mut self, offset: usize, out: &mut [u8]) {
        for (d, v) in out.iter_mut().zip(self.sound.iter().cycle().skip(offset % self.frame)) {
            *d = *v;
        }
    }
    fn store(&mut self, _: usize, _: &[u8]) {}
    fn publish(&mut self, status: Status) {
        self.written = status.consumed + u64::from(RING.get());
    }
    fn signal(&mut self) {}
}

#[cfg(feature = "heap")]
/// Units that this computer does in half a period. `clock` counts `steps` in a second. Takes a few milliseconds, and it
/// stops early when it has taken a tenth of a second.
pub fn measure(device: Format, period: u32, steps: u64, mut clock: impl FnMut() -> u64) -> Result<NonZeroU32, Refused> {
    const RUNS: usize = 12;
    const PERIODS: u64 = 4;
    let half = u128::from(period) * u128::from(steps) / (2 * u128::from(device.rate().max(1)));
    let begin = clock();
    let mut fits = u64::from(u32::MAX);
    let other = if device.rate() == 44_100 { 48_000 } else { 44_100 };
    // one stream that only copies, and one that needs the converter: on another processor either can be the slow one
    for format in [reference(device.rate(), device.channels() as u16), reference(other, 2)].into_iter().flatten() {
        let mut mixer = Mixer::new(device, period, 1, usize::MAX, true)?;
        let port = Ready { frame: format.frame_bytes() as usize, written: RING.get().into(), sound: 0.25f32.to_le_bytes().to_vec() };
        let mut stream = Box::new(Stream::new(port, format, RING, device, period)?);
        stream.start();
        if mixer.add(StreamId::MIN, stream).is_err() {
            return Err(Refused::NoMemory);
        }
        let mut out = orosi_audio_dsp::zeroed(period as usize * device.frame_bytes() as usize)?;
        // the best run counts, because other programs can only make it slower
        let mut best = u64::MAX;
        for run in 0..RUNS {
            let from = clock();
            for _ in 0..PERIODS {
                mixer.period(&mut out, 0, 0);
            }
            let to = clock();
            best = best.min(to.saturating_sub(from).max(1));
            if run > 0 && to.saturating_sub(begin) > steps / 10 {
                break;
            }
        }
        let done = u128::from(units(format, device, period)) * u128::from(PERIODS);
        fits = fits.min((done * half / u128::from(best)).min(u128::from(u32::MAX)) as u64);
    }
    let fits = fits.max(least(device, period)).min(u32::MAX.into()) as u32;
    Ok(NonZeroU32::new(fits).unwrap_or(NonZeroU32::MIN))
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::cell::Cell;

    fn format(rate: u32, channels: u16) -> Format {
        reference(rate, channels).unwrap()
    }

    #[test]
    fn the_work_grows_with_the_format() {
        let device = format(48_000, 2);
        let u = |rate, channels| units(format(rate, channels), device, 480);
        assert!(u(48_000, 2) < u(44_100, 1) && u(44_100, 1) < u(44_100, 2) && u(44_100, 2) < u(96_000, 2) && u(96_000, 2) < u(383_999, 8));
        // what was measured, in microseconds
        for (rate, channels, us) in [(44_100, 2, 17.4), (44_100, 1, 13.9), (8_000, 1, 11.1), (96_000, 2, 31.5), (96_001, 8, 88.4), (383_999, 2, 104.1), (383_999, 8, 345.6)] {
            let ratio = u(rate, channels) as f64 * 0.105e-3 / us;
            assert!((0.8..1.35).contains(&ratio), "{rate} {channels}: {ratio}");
        }
        assert!(is_ordinary(format(48_000, 2)) && !is_ordinary(format(48_001, 2)) && !is_ordinary(format(48_000, 3)));
    }

    #[test]
    fn input_frames_are_enough_and_not_many_too_many() {
        for from in [8_000, 11_025, 22_050, 44_100, 48_000, 88_200, 96_001, 192_000, 383_999, 384_000] {
            for to in [8_000, 44_100, 48_000, 96_000, 192_000, 384_000] {
                for period in [1, 80, to / 100, to / 10] {
                    let exact = (u64::from(period) * u64::from(from)).div_ceil(to.into());
                    let n = u64::from(input_frames(from, to, period));
                    assert!(n >= exact && n <= exact + u64::from(period.div_ceil(1000)), "{from} {to} {period}: {n}, exact {exact}");
                }
            }
        }
    }

    #[test]
    fn the_measurement_follows_the_clock_and_has_a_lowest_value() {
        for (rate, channels, period) in [(48_000, 2, 480), (44_100, 2, 441), (192_000, 8, 1920)] {
            let (device, time) = (format(rate, channels), Cell::new(0));
            // a clock that goes on by the same time whenever it is read
            let with = |step| { time.set(0); measure(device, period, 10_000_000, || { time.set(time.get() + step); time.get() }).unwrap().get() };
            let (fast, slow) = (with(1000), with(2000));
            assert!(fast / 2 <= slow + 1 && slow <= fast / 2 + 1, "{fast} {slow}");
            assert_eq!(u64::from(with(5_000_000)), least(device, period));
            assert_eq!(with(0), u32::MAX.min((u128::from(units(format(rate, channels), device, period)) * 4 * 50_000).min(u32::MAX.into()) as u32).min(with(0)));
        }
    }
}
