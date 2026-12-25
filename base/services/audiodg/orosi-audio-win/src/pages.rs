// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Shared memory of a stream, as the program sees it
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::handle::{Handle, SystemError};
use crate::shared::{Access, Shared};
use core::mem::offset_of;
use core::num::NonZeroU32;
use core::sync::atomic::{fence, Ordering};
use orosi_audio_proto::layout::{section_bytes, ClientPage, EnginePage, Heard, Pages, PAGE, PLAYABLE};

pub struct ProgramPages {
    engine: Shared,
    client: Shared,
}

impl ProgramPages {
    /// Maps both sections. The handles are closed, the memory stays.
    pub fn open(engine: Handle, client: Handle, capacity: NonZeroU32, frame_bytes: u32) -> Result<Self, SystemError> {
        const INVALID_PARAMETER: u32 = 87;
        let bytes = section_bytes(capacity.get(), frame_bytes).ok_or(SystemError(INVALID_PARAMETER))?;
        Ok(Self { engine: Shared::map(&engine, PAGE, Access::Read)?, client: Shared::map(&client, bytes, Access::Write)? })
    }
}

/// The sections of a recording.
pub struct RecordingPages {
    engine: Shared,
    client: Shared,
}

impl RecordingPages {
    /// As for `ProgramPages`.
    pub fn open(engine: Handle, client: Handle, capacity: NonZeroU32, frame_bytes: u32) -> Result<Self, SystemError> {
        const INVALID_PARAMETER: u32 = 87;
        let bytes = section_bytes(capacity.get(), frame_bytes).ok_or(SystemError(INVALID_PARAMETER))?;
        Ok(Self { engine: Shared::map(&engine, bytes, Access::Read)?, client: Shared::map(&client, PAGE, Access::Write)? })
    }

    pub fn playable(&self) -> bool {
        self.engine.load32(offset_of!(EnginePage, state)) == PLAYABLE
    }

    pub fn written(&self) -> u64 {
        self.engine.load64(offset_of!(EnginePage, counter))
    }

    pub fn lost(&self) -> u64 {
        self.engine.load64(offset_of!(EnginePage, lost_frames))
    }

    pub fn fetch(&self, offset: usize, samples: &mut [u8]) {
        self.engine.read(PAGE.saturating_add(offset), samples);
    }

    pub fn publish(&mut self, read: u64) {
        self.client.store64(offset_of!(ClientPage, counter), read);
    }
}

impl Pages for ProgramPages {
    fn playable(&self) -> bool {
        self.engine.load32(offset_of!(EnginePage, state)) == PLAYABLE
    }

    fn consumed(&self) -> u64 {
        self.engine.load64(offset_of!(EnginePage, counter))
    }

    fn heard(&self) -> Option<Heard> {
        const TRIES: u32 = 64;
        for _ in 0..TRIES {
            let sequence = self.engine.load32(offset_of!(EnginePage, sequence));
            let h = Heard { sequence, frames: self.engine.load64(offset_of!(EnginePage, played_frames)), time: self.engine.load64(offset_of!(EnginePage, played_qpc)) };
            fence(Ordering::SeqCst);
            if sequence % 2 == 0 && self.engine.load32(offset_of!(EnginePage, sequence)) == sequence {
                return Some(h);
            }
            core::hint::spin_loop();
        }
        None
    }

    fn copy(&mut self, offset: usize, samples: &[u8]) {
        self.client.write(PAGE.saturating_add(offset), samples);
    }

    fn publish(&mut self, written: u64) {
        self.client.store64(offset_of!(ClientPage, counter), written);
    }
}
