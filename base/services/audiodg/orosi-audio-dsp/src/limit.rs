// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Keeps the sum of all streams below full level
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Measured on Windows 11: sound up to 0.98 is unchanged, and above that the peak stays at 0.985 with the shape of the wave kept.
//! How that is done here is our own design. The sound is held back by one short block, so the gain can move down evenly
//! before a loud part arrives instead of jumping.

use alloc::vec;
use alloc::vec::Vec;

pub const CEILING: f32 = 0.985;
/// Time in which most of a reduction goes away again. Our choice until it has been measured.
const RELEASE_SECONDS: f32 = 0.1;

pub struct Limiter {
    channels: usize,
    /// samples in one block
    block: usize,
    held: Vec<f32>,
    /// highest gain that keeps the held block below the ceiling
    held_need: f32,
    gain: f32,
    release: f32,
}

impl Limiter {
    /// The period is split into at least 8 equal blocks.
    pub fn new(channels: usize, rate: u32, period_frames: u32) -> Self {
        let period = period_frames.max(1);
        let parts = (8..period).find(|n| period % n == 0).unwrap_or(period);
        let frames = period / parts;
        let block = frames as usize * channels.max(1);
        let release = (frames as f32 / rate.max(1) as f32 / RELEASE_SECONDS).min(1.0);
        Self { channels: channels.max(1), block, held: vec![0.0; block], held_need: 1.0, gain: 1.0, release }
    }

    pub fn delay_frames(&self) -> usize {
        self.block / self.channels
    }

    /// Works in place on one period.
    pub fn process(&mut self, period: &mut [f32]) {
        for block in period.chunks_exact_mut(self.block) {
            let peak = block.iter().fold(0.0f32, |m, v| m.max(v.abs()));
            let need = if peak > CEILING { CEILING / peak } else { 1.0 };
            // both ends of the ramp are low enough for the held block, so everything between them is too
            let end = (self.gain + (1.0 - self.gain) * self.release).min(self.held_need).min(need);
            let end = if end > 0.9999 { 1.0 } else { end };
            block.swap_with_slice(&mut self.held);
            if self.gain != 1.0 || end != 1.0 {
                let frames = (self.block / self.channels) as f32;
                let step = (end - self.gain) / frames;
                for (i, f) in block.chunks_exact_mut(self.channels).enumerate() {
                    let g = self.gain + step * i as f32;
                    f.iter_mut().for_each(|v| *v *= g);
                }
            }
            self.gain = end;
            self.held_need = need;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn tone(level: f32, frames: usize) -> Vec<f32> {
        (0..frames).flat_map(|n| { let v = level * (core::f32::consts::TAU * 440.0 * n as f32 / 48000.0).sin(); [v, v] }).collect()
    }

    fn run(mut x: Vec<f32>) -> (Vec<f32>, usize) {
        let mut l = Limiter::new(2, 48000, 480);
        x.chunks_exact_mut(960).for_each(|p| l.process(p));
        (x, l.delay_frames())
    }

    fn peak(x: &[f32]) -> f32 {
        x.iter().fold(0.0, |m, v| m.max(v.abs()))
    }

    #[test]
    fn quiet_sound_is_only_late() {
        let x = tone(0.98, 4800);
        let (y, d) = run(x.clone());
        assert_eq!(d, 60);
        assert_eq!(y[2 * d..], x[..x.len() - 2 * d]);
    }

    #[test]
    fn loud_sound_stays_at_the_ceiling() {
        for level in [0.99, 1.0, 1.5, 4.0, 100.0] {
            let (y, _) = run(tone(level, 48000));
            assert!(peak(&y) <= CEILING + 1e-5, "{level}: {}", peak(&y));
            let settled = peak(&y[y.len() / 2..]);
            assert!(settled > 0.97, "{level}: {settled}");
        }
    }

    #[test]
    fn the_wave_keeps_its_shape() {
        let (y, d) = run(tone(4.0, 48000));
        let x = tone(4.0, 48000);
        let (mut low, mut high) = (f32::MAX, 0.0f32);
        for n in (40000..90000).step_by(2) {
            let v = x[n - 2 * d];
            if v.abs() > 1.0 {
                low = low.min(y[n] / v);
                high = high.max(y[n] / v);
            }
        }
        assert!(high / low < 1.03, "gain moves between {low} and {high}");
    }

    #[test]
    fn full_level_comes_back() {
        let mut x = tone(4.0, 4800);
        x.extend(tone(0.5, 96000));
        let (y, _) = run(x);
        assert!((peak(&y[150_000..]) - 0.5).abs() < 0.001);
    }

    #[test]
    fn a_single_click_never_passes() {
        for at in 0..960 {
            let mut x = vec![0.1; 2880];
            x[at + 900] = -50.0;
            assert!(peak(&run(x).0) <= CEILING + 1e-5, "{at}");
        }
    }

    #[test]
    fn every_period_length_works() {
        for period in 1..600 {
            let l = Limiter::new(2, 48000, period);
            assert_eq!(period as usize % l.delay_frames(), 0);
        }
    }
}
