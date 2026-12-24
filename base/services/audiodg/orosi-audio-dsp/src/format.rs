// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Conversion between device or program samples and 32-bit float
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Full scale is 1.0 = 2^(bits - 1). 16-bit and 24-bit samples survive the way to float and back unchanged.

/// How one sample is stored. All formats are little endian.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Sample {
    U8,
    S16,
    S24,
    /// 32-bit container with this many valid bits at the top (1 to 32).
    S32(u8),
    F32,
}

impl Sample {
    pub const fn bytes(self) -> usize {
        match self {
            Sample::U8 => 1,
            Sample::S16 => 2,
            Sample::S24 => 3,
            Sample::S32(_) | Sample::F32 => 4,
        }
    }

    /// The byte that silence consists of.
    pub const fn silence(self) -> u8 {
        match self {
            Sample::U8 => 0x80,
            _ => 0,
        }
    }
}

/// Far above any real sound (+42 dB), so a number of this size is damage. Windows 11 plays 127.998 and not 128.002.
const DAMAGED: f32 = 128.0;

/// Nobody hears less than this (-300 dB). The processor needs far longer for numbers close to the smallest one there is,
/// and with this limit neither the rate converter nor a volume leads there.
const NOTHING: f32 = 1e-15;

/// `false` also for NaN and infinity.
#[inline]
fn is_usable(v: f32) -> bool {
    v.abs() < DAMAGED
}

#[inline]
pub fn usable_or_zero(v: f32) -> f32 {
    if is_usable(v) { v } else { 0.0 }
}

/// Converts as many whole samples as both slices hold and returns the count.
///
/// One damaged sample silences all of them, as on Windows 11 for a period: what lies around it is not trusted either, and
/// it cannot hold down the sound of others.
pub fn decode(kind: Sample, src: &[u8], dst: &mut [f32]) -> usize {
    let mut n = 0;
    let pairs = src.chunks_exact(kind.bytes()).zip(dst.iter_mut());
    match kind {
        Sample::U8 => pairs.for_each(|(s, d)| { *d = (f32::from(s[0]) - 128.0) / 128.0; n += 1; }),
        Sample::S16 => pairs.for_each(|(s, d)| { *d = f32::from(i16::from_le_bytes([s[0], s[1]])) / 32768.0; n += 1; }),
        Sample::S24 => pairs.for_each(|(s, d)| { *d = (i32::from_le_bytes([0, s[0], s[1], s[2]]) >> 8) as f32 / 8_388_608.0; n += 1; }),
        Sample::S32(valid) => {
            let mask = valid_mask(valid);
            pairs.for_each(|(s, d)| { *d = (i32::from_le_bytes([s[0], s[1], s[2], s[3]]) & mask) as f32 / 2_147_483_648.0; n += 1; });
        }
        Sample::F32 => {
            let mut usable = true;
            pairs.for_each(|(s, d)| {
                let v = f32::from_le_bytes([s[0], s[1], s[2], s[3]]);
                usable &= is_usable(v);
                *d = if v.abs() < NOTHING { 0.0 } else { v };
                n += 1;
            });
            if !usable {
                dst.iter_mut().take(n).for_each(|d| *d = 0.0);
            }
        }
    }
    n
}

/// Converts back, rounds to the nearest value and holds everything above full scale at full scale. Returns the count.
pub fn encode(kind: Sample, src: &[f32], dst: &mut [u8]) -> usize {
    let mut n = 0;
    let pairs = src.iter().zip(dst.chunks_exact_mut(kind.bytes()));
    match kind {
        Sample::U8 => pairs.for_each(|(s, d)| { d[0] = (quantise(*s, 128.0) + 128) as u8; n += 1; }),
        Sample::S16 => pairs.for_each(|(s, d)| { d.copy_from_slice(&(quantise(*s, 32768.0) as i16).to_le_bytes()); n += 1; }),
        Sample::S24 => pairs.for_each(|(s, d)| { d.copy_from_slice(&quantise(*s, 8_388_608.0).to_le_bytes()[..3]); n += 1; }),
        Sample::S32(valid) => {
            let mask = valid_mask(valid);
            pairs.for_each(|(s, d)| { d.copy_from_slice(&(quantise(*s, 2_147_483_648.0) & mask).to_le_bytes()); n += 1; });
        }
        Sample::F32 => pairs.for_each(|(s, d)| { d.copy_from_slice(&usable_or_zero(*s).to_le_bytes()); n += 1; }),
    }
    n
}

fn valid_mask(valid: u8) -> i32 {
    match valid {
        1..=31 => i32::MIN >> (valid - 1),
        _ => -1,
    }
}

/// Rounds half away from zero. NaN becomes 0.
#[inline]
fn quantise(v: f32, scale: f64) -> i32 {
    let x = f64::from(v) * scale;
    let x = if x < 0.0 { x - 0.5 } else { x + 0.5 };
    x.clamp(-scale, scale - 1.0) as i32
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::vec;
    use std::vec::Vec;

    fn round_trip(kind: Sample, bytes: &[u8]) {
        let mut f = vec![0.0; bytes.len() / kind.bytes()];
        assert_eq!(decode(kind, bytes, &mut f), f.len());
        let mut back = vec![0xAA; bytes.len()];
        assert_eq!(encode(kind, &f, &mut back), f.len());
        assert_eq!(back, bytes, "{kind:?}");
    }

    #[test]
    fn every_8_and_16_bit_value_survives() {
        round_trip(Sample::U8, &(0..=255).collect::<Vec<u8>>());
        round_trip(Sample::S16, &(i16::MIN..=i16::MAX).flat_map(i16::to_le_bytes).collect::<Vec<u8>>());
    }

    #[test]
    fn every_24_bit_value_survives() {
        for start in (-8_388_608..8_388_608).step_by(1 << 20) {
            let bytes: Vec<u8> = (start..start + (1 << 20)).flat_map(|v: i32| { let b = v.to_le_bytes(); [b[0], b[1], b[2]] }).collect();
            round_trip(Sample::S24, &bytes);
        }
    }

    #[test]
    fn padding_bits_are_ignored_and_written_as_zero() {
        let mut f = [0.0; 1];
        decode(Sample::S32(24), &0x1234_56FFi32.to_le_bytes(), &mut f);
        let mut out = [0; 4];
        encode(Sample::S32(24), &f, &mut out);
        assert_eq!(i32::from_le_bytes(out), 0x1234_5600);
    }

    #[test]
    fn a_damaged_float_silences_everything_around_it() {
        let go = |bad: f32| {
            let bytes: Vec<u8> = [0.5, -4.0, bad, 0.25].iter().flat_map(|v| v.to_le_bytes()).collect();
            let mut f = [9.0; 5];
            assert_eq!(decode(Sample::F32, &bytes, &mut f), 4);
            f
        };
        for bad in [f32::NAN, f32::INFINITY, f32::NEG_INFINITY, 3e38, 128.0, -128.002] {
            assert_eq!(go(bad), [0.0, 0.0, 0.0, 0.0, 9.0], "{bad}");
        }
        for good in [127.998, -127.998, 0.0, 1e-14, -1e-14] {
            assert_eq!(go(good), [0.5, -4.0, good, 0.25, 9.0]);
        }
        for tiny in [1e-16, -1e-16, 1e-40, -1e-44] {
            assert_eq!(go(tiny), [0.5, -4.0, 0.0, 0.25, 9.0], "{tiny}: silence, and no damage");
        }
    }

    #[test]
    fn too_loud_is_held_at_full_scale() {
        let src = [2.0, -2.0, 1.0, -1.0, f32::MAX, f32::MIN, f32::NAN];
        let mut out = [0; 14];
        encode(Sample::S16, &src, &mut out);
        let v: Vec<i16> = out.chunks(2).map(|b| i16::from_le_bytes([b[0], b[1]])).collect();
        assert_eq!(v, [32767, -32768, 32767, -32768, 32767, -32768, 0]);
        let mut out = [0; 28];
        encode(Sample::S32(32), &src, &mut out);
        assert_eq!(i32::from_le_bytes([out[0], out[1], out[2], out[3]]), i32::MAX);
        assert_eq!(i32::from_le_bytes([out[4], out[5], out[6], out[7]]), i32::MIN);
    }

    #[test]
    fn short_slices_convert_whole_samples_only() {
        let mut f = [9.0; 4];
        assert_eq!(decode(Sample::S24, &[0; 8], &mut f), 2);
        assert_eq!(f[2], 9.0);
        assert_eq!(encode(Sample::S16, &[0.0; 4], &mut [0; 5]), 2);
    }
}
