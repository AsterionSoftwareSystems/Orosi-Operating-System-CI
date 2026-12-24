// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Adding streams together
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! A volume change is spread over one block, because a jump in the middle of a wave is heard as a click.

use crate::format::usable_or_zero;

/// Volume of one stream, moving from the last block's value to the new one.
#[derive(Clone, Copy, Debug)]
pub struct Gain {
    now: f32,
    target: f32,
}

impl Gain {
    pub fn new(v: f32) -> Self {
        let v = Self::checked(v).unwrap_or(0.0);
        Self { now: v, target: v }
    }

    /// Accepts 0 to 1. Anything else, NaN included, is refused and changes nothing.
    pub fn set(&mut self, v: f32) -> bool {
        match Self::checked(v) {
            Some(v) => { self.target = v; true }
            None => false,
        }
    }

    fn checked(v: f32) -> Option<f32> {
        // below -200 dB it is silence, and the products stay far from the smallest numbers, which are slow
        (0.0..=1.0).contains(&v).then_some(if v < 1e-10 { 0.0 } else { v })
    }
}

/// Adds `src` to `acc`. Both hold whole frames of `channels` samples; the shorter one decides.
pub fn add(acc: &mut [f32], src: &[f32], channels: usize, gain: &mut Gain) {
    if channels == 0 {
        return;
    }
    let frames = acc.len().min(src.len()) / channels;
    if gain.now == gain.target {
        let g = gain.now;
        if g != 0.0 {
            acc.iter_mut().zip(src).take(frames * channels).for_each(|(a, s)| *a += *s * g);
        }
        return;
    }
    let step = (gain.target - gain.now) / frames.max(1) as f32;
    for (i, (a, s)) in acc.chunks_exact_mut(channels).zip(src.chunks_exact(channels)).enumerate() {
        let g = gain.now + step * (i + 1) as f32;
        a.iter_mut().zip(s).for_each(|(a, s)| *a += *s * g);
    }
    if frames != 0 {
        gain.now = gain.target;
    }
}

/// Largest absolute value, for level meters.
pub fn peak(samples: &[f32]) -> f32 {
    samples.iter().fold(0.0, |m, v| m.max(usable_or_zero(*v).abs()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn full_volume_changes_nothing() {
        let src = [0.1, -0.2, 0.3, -0.4];
        let mut acc = [0.0; 4];
        add(&mut acc, &src, 2, &mut Gain::new(1.0));
        assert_eq!(acc, src);
    }

    #[test]
    fn streams_add_up_above_full_scale() {
        let mut acc = [0.0; 2];
        for _ in 0..3 {
            add(&mut acc, &[0.75; 2], 2, &mut Gain::new(1.0));
        }
        assert_eq!(acc, [2.25; 2]);
    }

    #[test]
    fn volume_moves_evenly_and_arrives() {
        let mut g = Gain::new(0.0);
        assert!(g.set(1.0));
        let mut acc = [0.0; 8];
        add(&mut acc, &[1.0; 8], 2, &mut g);
        assert_eq!(acc, [0.25, 0.25, 0.5, 0.5, 0.75, 0.75, 1.0, 1.0]);
        let mut acc = [0.0; 2];
        add(&mut acc, &[1.0; 2], 2, &mut g);
        assert_eq!(acc, [1.0; 2]);
    }

    #[test]
    fn bad_volumes_are_refused() {
        let mut g = Gain::new(0.5);
        for v in [f32::NAN, f32::INFINITY, -0.1, 1.1] {
            assert!(!g.set(v));
        }
        let mut acc = [0.0];
        add(&mut acc, &[1.0], 1, &mut g);
        assert_eq!(acc, [0.5]);
    }

    #[test]
    fn peak_ignores_bad_values() {
        assert_eq!(peak(&[0.1, -0.6, f32::NAN, f32::INFINITY]), 0.6);
    }
}
