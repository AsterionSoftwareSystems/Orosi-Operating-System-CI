// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The two shared sections of a stream
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Each section starts with one page and continues with samples. The types describe offsets only: shared memory is never
//! seen through a reference to them, because the other process can change it at any time.

use core::mem::{offset_of, size_of};

pub const PAGE: usize = 4096;
pub const MAGIC: u32 = 0x3141_534F; // "OSA1"
pub const VERSION: u32 = 1;

/// `state` in the engine's page. The first two are written by the engine, the last by the service.
pub const PLAYABLE: u32 = 1;
/// The program wrote an impossible counter.
pub const FAULTED: u32 = 2;
/// The engine or the device is gone.
pub const INVALIDATED: u32 = 3;

/// Written by the program, read by the engine.
#[repr(C, align(8))]
pub struct ClientPage {
    /// Frames written (playback) or read (capture). Only grows. The only value here that the engine reads.
    pub counter: u64,
    pub reserved: [u64; 511],
}

/// Written by the engine, mapped read-only by the program.
#[repr(C, align(8))]
pub struct EnginePage {
    pub magic: u32,
    pub version: u32,
    pub state: u32,
    pub last_error: u32,
    pub capacity_frames: u32,
    pub frame_bytes: u32,
    pub rate: u32,
    pub period_frames: u32,
    /// Frames consumed (playback) or written (capture).
    pub counter: u64,
    pub reserved1: [u64; 3],
    /// Odd while the three values below are being changed.
    pub sequence: u32,
    pub reserved2: u32,
    pub played_frames: u64,
    pub played_qpc: u64,
    pub lost_frames: u64,
    pub reserved3: [u64; 500],
}

const _: () = {
    assert!(size_of::<ClientPage>() == PAGE && size_of::<EnginePage>() == PAGE);
    assert!(offset_of!(ClientPage, counter) == 0);
    assert!(offset_of!(EnginePage, state) == 8);
    assert!(offset_of!(EnginePage, capacity_frames) == 16);
    assert!(offset_of!(EnginePage, counter) == 32);
    assert!(offset_of!(EnginePage, sequence) == 64);
    assert!(offset_of!(EnginePage, played_frames) == 72);
    assert!(offset_of!(EnginePage, lost_frames) == 88);
};

/// One line of the table of peaks, which the engine and the service share. No program sees it.
#[repr(C, align(8))]
pub struct LevelEntry {
    /// Number of the stream or of the device in the engine. 0: free.
    pub number: u64,
    /// The number of the device in the engine.
    pub device: u32,
    pub channels: u32,
    pub peaks: [u32; 8],
    pub reserved: [u32; 4],
}

/// Lines for streams, and after them those for devices.
pub const LEVEL_STREAMS: usize = 256;
pub const LEVEL_DEVICES: usize = 64;
pub const LEVELS_BYTES: usize = (LEVEL_STREAMS + LEVEL_DEVICES) * size_of::<LevelEntry>();

const _: () = assert!(size_of::<LevelEntry>() == 64 && offset_of!(LevelEntry, number) == 0);

pub const fn level_at(place: usize) -> usize {
    place * size_of::<LevelEntry>()
}

/// The two sections, as the program sees them.
pub trait Pages {
    /// The stream is neither broken nor over.
    fn playable(&self) -> bool;
    /// The engine's counter, read once.
    fn consumed(&self) -> u64;
    /// Values that belong together. `None` if the engine never left them alone long enough.
    fn heard(&self) -> Option<Heard>;
    /// Copies samples into the ring. They do not cross its end.
    fn copy(&mut self, offset: usize, samples: &[u8]);
    fn publish(&mut self, written: u64);
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Heard {
    /// Changes with every new state.
    pub sequence: u32,
    pub frames: u64,
    /// Performance counter that belongs to `frames`.
    pub time: u64,
}

/// Bytes of a section that holds `capacity` frames after its page. `None` if that does not fit the limit for one stream.
pub fn section_bytes(capacity: u32, frame_bytes: u32) -> Option<usize> {
    let data = u64::from(capacity).checked_mul(u64::from(frame_bytes))?;
    let all = data.checked_add(PAGE as u64)?;
    if data == 0 || all > MAX_STREAM_BYTES { None } else { usize::try_from(all).ok() }
}

/// The largest ring that a stream can have, for frames of this size.
pub fn most_frames(frame_bytes: u32) -> u32 {
    (MAX_STREAM_BYTES as u32 - PAGE as u32).checked_div(frame_bytes).unwrap_or(0)
}

pub const MAX_STREAM_BYTES: u64 = 16 << 20;

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn section_sizes() {
        assert_eq!(section_bytes(480, 4), Some(PAGE + 1920));
        for (c, f) in [(0, 4), (480, 0), (u32::MAX, u32::MAX), (1 << 22, 4)] {
            assert_eq!(section_bytes(c, f), None, "{c} {f}");
        }
        assert_eq!(most_frames(0), 0);
        for f in [1, 3, 4, 8, 32] {
            assert!(section_bytes(most_frames(f), f).is_some() && section_bytes(most_frames(f) + 1, f).is_none(), "{f}");
        }
    }
}
