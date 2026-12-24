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

/// Bytes of a section that holds `capacity` frames after its page. `None` if that does not fit the limit for one stream.
pub fn section_bytes(capacity: u32, frame_bytes: u32) -> Option<usize> {
    let data = u64::from(capacity).checked_mul(u64::from(frame_bytes))?;
    let all = data.checked_add(PAGE as u64)?;
    if data == 0 || all > MAX_STREAM_BYTES { None } else { usize::try_from(all).ok() }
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
    }
}
