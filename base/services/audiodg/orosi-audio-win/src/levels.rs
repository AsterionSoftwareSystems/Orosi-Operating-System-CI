// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The table of peaks for level meters
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! The engine writes a peak for each channel in every period, and the service reads it whenever a program asks. Only these two
//! have the table. The values are for the eye: nothing is decided with them.

use crate::handle::{Handle, SystemError};
use crate::shared::{section, Access, Shared};
use orosi_audio_proto::layout::{level_at, LevelEntry, LEVELS_BYTES, LEVEL_DEVICES, LEVEL_STREAMS};
use orosi_audio_proto::message::{StreamId, VOLUMES};
use core::mem::offset_of;

/// Peaks, and for how many channels.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Peaks {
    pub channels: u32,
    pub values: [f32; VOLUMES],
}

pub struct Levels {
    table: Shared,
}

#[cfg(feature = "heap")]
/// One line of the table, which belongs to one stream or device of the engine.
pub struct Line {
    table: alloc::sync::Arc<Levels>,
    at: usize,
}

impl Levels {
    /// For the service: a new table of zeros, and the handle that engines get.
    pub fn new() -> Result<(Handle, Self), SystemError> {
        let s = section(LEVELS_BYTES)?;
        let table = Shared::map(&s, LEVELS_BYTES, Access::Write)?;
        Ok((s, Self { table }))
    }

    /// For the engine. What an engine before this one has left in the table goes.
    pub fn open(section: &Handle) -> Result<Self, SystemError> {
        let table = Shared::map(section, LEVELS_BYTES, Access::Write)?;
        for place in 0..LEVEL_STREAMS + LEVEL_DEVICES {
            table.store64(level_at(place), 0);
        }
        Ok(Self { table })
    }

#[cfg(feature = "heap")]
    /// A free line. Only one thread asks for lines.
    pub fn line(self: &alloc::sync::Arc<Self>, of: Owner, channels: usize) -> Option<Line> {
        let (mut places, number, device) = match of {
            Owner::Stream(id, device) => (0..LEVEL_STREAMS, id.get(), device),
            Owner::Device(n) => (LEVEL_STREAMS..LEVEL_STREAMS + LEVEL_DEVICES, u64::from(n), n),
        };
        let at = level_at(places.find(|p| self.table.load64(level_at(*p)) == 0)?);
        self.put(at, &[0.0; VOLUMES]);
        self.table.store32(at + offset_of!(LevelEntry, channels), channels as u32);
        self.table.store32(at + offset_of!(LevelEntry, device), device);
        self.table.store64(at, number);
        Some(Line { table: self.clone(), at })
    }

#[cfg(feature = "heap")]
    fn put(&self, at: usize, values: &[f32; VOLUMES]) {
        for (i, v) in values.iter().enumerate() {
            self.table.store32(at + offset_of!(LevelEntry, peaks) + 4 * i, v.to_bits());
        }
    }

    fn find(&self, places: core::ops::Range<usize>, number: u64) -> Option<usize> {
        places.map(level_at).find(|at| number != 0 && self.table.load64(*at) == number)
    }

    fn read(&self, at: usize) -> Peaks {
        let mut p = Peaks { channels: self.table.load32(at + offset_of!(LevelEntry, channels)).min(VOLUMES as u32), ..Peaks::default() };
        for (i, v) in p.values.iter_mut().enumerate().take(p.channels as usize) {
            let peak = f32::from_bits(self.table.load32(at + offset_of!(LevelEntry, peaks) + 4 * i));
            // the engine is another process
            *v = if peak.is_finite() && peak > 0.0 { peak } else { 0.0 };
        }
        p
    }

    /// Of a stream before its volumes. Nothing if the engine does not have it.
    pub fn stream(&self, number: u64) -> Option<Peaks> {
        self.find(0..LEVEL_STREAMS, number).map(|at| self.read(at))
    }

    /// Of everything that the device of this stream plays.
    pub fn device_of(&self, number: u64) -> Option<Peaks> {
        let at = self.find(0..LEVEL_STREAMS, number)?;
        let device = self.table.load32(at + offset_of!(LevelEntry, device));
        self.find(LEVEL_STREAMS..LEVEL_STREAMS + LEVEL_DEVICES, device.into()).map(|at| self.read(at))
    }
}

#[cfg(feature = "heap")]
pub enum Owner {
    /// with the number of its device in the engine
    Stream(StreamId, u32),
    Device(u32),
}

#[cfg(feature = "heap")]
impl Line {
    pub fn write(&self, values: &[f32; VOLUMES]) {
        self.table.put(self.at, values);
    }
}

#[cfg(feature = "heap")]
impl Drop for Line {
    fn drop(&mut self) {
        self.table.table.store64(self.at, 0);
    }
}
