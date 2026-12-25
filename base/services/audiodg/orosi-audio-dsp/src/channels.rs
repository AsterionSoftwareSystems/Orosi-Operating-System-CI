// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Mapping between channel layouts
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! The weights for a stereo device were measured on Windows 11 (26100). For other devices they are our choice, after
//! broadcast practice (ITU-R BS.775: 0.7071 for centre and surround).

use crate::MAX_CHANNELS;

const HALF_POWER: f32 = core::f32::consts::FRAC_1_SQRT_2;
const FL: u32 = 0x1;
const FR: u32 = 0x2;
const FC: u32 = 0x4;
const LFE: u32 = 0x8;
const BL: u32 = 0x10;
const BR: u32 = 0x20;
const BC: u32 = 0x100;
const SL: u32 = 0x200;
const SR: u32 = 0x400;
/// Weights of a speaker at the back or the side for the near and the far one of two speakers. Their squares add up to 1.
const BACK: (f32, f32) = (0.8526, 0.5225);
const SIDE: (f32, f32) = (0.9135, 0.4068);
const BASS: f32 = 0.31;

/// One weight for each pair of output and input channel.
#[derive(Clone, Debug)]
pub struct Matrix {
    inputs: usize,
    outputs: usize,
    weight: [[f32; MAX_CHANNELS]; MAX_CHANNELS],
}

/// The usual speaker positions for a channel count, used when a format names none.
pub const fn default_mask(channels: usize) -> u32 {
    match channels {
        1 => FC,
        2 => FL | FR,
        3 => FL | FR | FC,
        4 => FL | FR | BL | BR,
        5 => FL | FR | FC | BL | BR,
        6 => FL | FR | FC | LFE | BL | BR,
        7 => FL | FR | FC | LFE | BC | SL | SR,
        8 => FL | FR | FC | LFE | BL | BR | SL | SR,
        _ => 0,
    }
}

/// Speaker position of channel `index`, or 0 if the mask names fewer channels.
fn speaker(mask: u32, index: usize) -> u32 {
    let mut left = mask;
    for _ in 0..index {
        left &= left.wrapping_sub(1);
    }
    left & left.wrapping_neg()
}

impl Matrix {
    /// `None` if a channel count is 0 or above the limit. A mask that does not fit the count is replaced by the usual one.
    pub fn new(inputs: usize, in_mask: u32, outputs: usize, out_mask: u32) -> Option<Self> {
        if !(1..=MAX_CHANNELS).contains(&inputs) || !(1..=MAX_CHANNELS).contains(&outputs) {
            return None;
        }
        let fit = |mask: u32, n: usize| if mask.count_ones() as usize == n { mask } else { default_mask(n) };
        let (im, om) = (fit(in_mask, inputs), fit(out_mask, outputs));
        let mut m = Self { inputs, outputs, weight: [[0.0; MAX_CHANNELS]; MAX_CHANNELS] };
        for i in 0..inputs {
            let s = speaker(im, i);
            if inputs == 1 && outputs > 1 && om & (FL | FR) == FL | FR {
                m.put(om, FL, i, 1.0);
                m.put(om, FR, i, 1.0);
            } else if outputs == 1 {
                m.weight[0][i] = if s == LFE && inputs > 1 { 0.0 } else { 1.0 };
            } else if in_mask == 0 {
                // a format that names no speakers goes straight through, and what is left over is not heard
                if let Some(row) = m.weight[..outputs].get_mut(i) {
                    row[i] = 1.0;
                }
            } else if !m.put(om, s, i, 1.0) {
                m.fold(om, s, i);
            }
        }
        m.limit();
        Some(m)
    }

    fn put(&mut self, mask: u32, speaker_bit: u32, input: usize, w: f32) -> bool {
        if speaker_bit == 0 || mask & speaker_bit == 0 {
            return false;
        }
        let out = (mask & (speaker_bit - 1)).count_ones() as usize;
        match self.weight[..self.outputs].get_mut(out) {
            Some(row) => { row[input] += w; true }
            None => false,
        }
    }

    /// The output has no such speaker: send the sound to its neighbours.
    fn fold(&mut self, om: u32, s: u32, i: usize) {
        if om == FL | FR {
            let (left, right) = match s {
                BL => BACK,
                BR => (BACK.1, BACK.0),
                SL => SIDE,
                SR => (SIDE.1, SIDE.0),
                LFE => (BASS, BASS),
                _ => (HALF_POWER, HALF_POWER),
            };
            self.put(om, FL, i, left);
            self.put(om, FR, i, right);
            return;
        }
        match s {
            FC => { self.put(om, FL, i, HALF_POWER); self.put(om, FR, i, HALF_POWER); }
            BL | SL => { let _ = self.put(om, if s == BL { SL } else { BL }, i, 1.0) || self.put(om, FL, i, HALF_POWER); }
            BR | SR => { let _ = self.put(om, if s == BR { SR } else { BR }, i, 1.0) || self.put(om, FR, i, HALF_POWER); }
            BC => {
                let _ = self.put(om, BL, i, HALF_POWER) && self.put(om, BR, i, HALF_POWER)
                    || self.put(om, FL, i, 0.5) && self.put(om, FR, i, 0.5);
            }
            LFE => {}
            _ => { let _ = self.put(om, FC, i, 1.0) || self.put(om, FL, i, HALF_POWER) && self.put(om, FR, i, HALF_POWER); }
        }
    }

    /// Scales everything down together so that no output can exceed the loudest input.
    fn limit(&mut self) {
        let top = self.weight.iter().map(|r| r.iter().sum::<f32>()).fold(1.0, f32::max);
        self.weight.iter_mut().flatten().for_each(|w| *w /= top);
    }

    pub fn is_identity(&self) -> bool {
        self.inputs == self.outputs
            && (0..self.outputs).all(|o| (0..self.inputs).all(|i| self.weight[o][i] == if o == i { 1.0 } else { 0.0 }))
    }

    /// Converts whole frames and returns their number.
    pub fn apply(&self, src: &[f32], dst: &mut [f32]) -> usize {
        let mut n = 0;
        for (s, d) in src.chunks_exact(self.inputs).zip(dst.chunks_exact_mut(self.outputs)) {
            for (o, row) in d.iter_mut().zip(&self.weight) {
                *o = s.iter().zip(row).map(|(s, w)| s * w).sum();
            }
            n += 1;
        }
        n
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn map(i: usize, o: usize, src: &[f32]) -> std::vec::Vec<f32> {
        let mut d = std::vec![0.0; o];
        assert_eq!(Matrix::new(i, default_mask(i), o, default_mask(o)).unwrap().apply(src, &mut d), 1);
        d
    }

    #[test]
    fn same_layout_is_untouched() {
        for n in 1..=MAX_CHANNELS {
            assert!(Matrix::new(n, 0, n, 0).unwrap().is_identity(), "{n}");
        }
    }

    #[test]
    fn mono_and_stereo() {
        assert_eq!(map(1, 2, &[0.5]), [0.5, 0.5]);
        assert_eq!(map(2, 1, &[0.5, 0.25]), [0.375]);
        assert_eq!(map(2, 6, &[0.5, 0.25]), [0.5, 0.25, 0.0, 0.0, 0.0, 0.0]);
    }

    #[test]
    fn surround_to_stereo_keeps_sides_apart_and_never_exceeds_full_scale() {
        let left = map(6, 2, &[1.0, 0.0, 0.0, 0.0, 1.0, 0.0]);
        assert!(left[0] > 0.5 && left[1] < 0.2);
        for n in 3..=MAX_CHANNELS {
            for v in map(n, 2, &[1.0; MAX_CHANNELS][..n]) {
                assert!(v > 0.5 && v <= 1.0 + 1e-6, "{n}: {v}");
            }
        }
    }

    #[test]
    fn stereo_weights_are_those_measured_on_windows() {
        // left and right for each channel, as conv.c printed them on Windows 11
        let w11: [(usize, u32, &[(f32, f32)]); 6] = [
            (3, 0x7, &[(0.586, 0.0), (0.0, 0.586), (0.414, 0.414)]),
            (4, 0x33, &[(0.421, 0.0), (0.0, 0.421), (0.359, 0.220), (0.220, 0.359)]),
            (5, 0x37, &[(0.324, 0.0), (0.0, 0.324), (0.229, 0.229), (0.277, 0.170), (0.170, 0.277)]),
            (6, 0x3f, &[(0.295, 0.0), (0.0, 0.295), (0.208, 0.208), (0.091, 0.091), (0.252, 0.155), (0.155, 0.252)]),
            (7, 0x70f, &[(0.247, 0.0), (0.0, 0.247), (0.174, 0.174), (0.077, 0.077), (0.174, 0.174), (0.226, 0.101), (0.101, 0.226)]),
            (8, 0x63f, &[(0.212, 0.0), (0.0, 0.212), (0.150, 0.150), (0.067, 0.067), (0.181, 0.111), (0.111, 0.181), (0.194, 0.086), (0.086, 0.194)]),
        ];
        for (n, mask, channels) in w11 {
            let m = Matrix::new(n, mask, 2, 3).unwrap();
            for (i, (left, right)) in channels.iter().enumerate() {
                let ours = (m.weight[0][i], m.weight[1][i]);
                assert!((ours.0 - left).abs() < 0.0016 && (ours.1 - right).abs() < 0.0016, "{n} channels, {i}: {ours:?}");
            }
        }
    }

    #[test]
    fn a_format_without_speakers_goes_straight_through() {
        let hear = |i: usize, o: usize, src: &[f32]| {
            let mut d = std::vec![0.0; o];
            assert_eq!(Matrix::new(i, 0, o, default_mask(o)).unwrap().apply(src, &mut d), 1);
            d
        };
        assert_eq!(hear(6, 2, &[0.1, 0.2, 0.3, 0.4, 0.5, 0.6]), [0.1, 0.2]);
        assert_eq!(hear(4, 6, &[0.1, 0.2, 0.3, 0.4]), [0.1, 0.2, 0.3, 0.4, 0.0, 0.0]);
        assert_eq!(hear(1, 2, &[0.5]), [0.5, 0.5]);
    }

    #[test]
    fn every_pair_works_and_only_the_bass_channel_may_disappear() {
        for i in 1..=MAX_CHANNELS {
            for o in 1..=MAX_CHANNELS {
                let m = Matrix::new(i, default_mask(i), o, default_mask(o)).unwrap();
                for c in 0..i {
                    let heard: f32 = (0..o).map(|r| m.weight[r][c]).sum();
                    assert!(heard > 0.0 || speaker(default_mask(i), c) == LFE, "{i} to {o}, channel {c}");
                }
            }
        }
    }

    #[test]
    fn bad_counts_are_refused_and_bad_masks_replaced() {
        assert!(Matrix::new(0, 0, 2, 0).is_none());
        assert!(Matrix::new(2, 0, 9, 0).is_none());
        assert!(Matrix::new(2, u32::MAX, 2, 0x4).unwrap().is_identity());
    }
}
