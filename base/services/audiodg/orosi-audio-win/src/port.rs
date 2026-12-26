// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Shared memory and event of one stream, seen from the engine
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::handle::{Event, Handle, SystemError};
use crate::levels::Line;
use crate::shared::{Access, Shared};
use core::mem::offset_of;
use core::num::NonZeroU32;
use core::sync::atomic::{fence, Ordering};
use orosi_audio_engine::stream::{Port, Status};
use orosi_audio_proto::format::Format;
use orosi_audio_proto::message::Volumes;
use orosi_audio_proto::layout::{section_bytes, ClientPage, EnginePage, FAULTED, INVALIDATED, MAGIC, PAGE, PLAYABLE, VERSION};

pub struct StreamPort {
    engine: Shared,
    client: Shared,
    event: Option<Event>,
    sequence: u32,
    last: Option<Status>,
    meter: Option<Line>,
}

impl StreamPort {
    /// Maps both sections and fills in the head of the engine's page. The handles are closed, the memory stays. The samples
    /// follow the page of the side that writes them, which is the engine for a recording.
    pub fn open(engine: Handle, client: Handle, format: Format, capacity: NonZeroU32, period: u32, records: bool) -> Result<Self, SystemError> {
        const INVALID_PARAMETER: u32 = 87;
        let bytes = section_bytes(capacity.get(), format.frame_bytes()).ok_or(SystemError(INVALID_PARAMETER))?;
        let (own, other) = if records { (bytes, PAGE) } else { (PAGE, bytes) };
        let p = Self { engine: Shared::map(&engine, own, Access::Write)?, client: Shared::map(&client, other, Access::Read)?, event: None, sequence: 0, last: None, meter: None };
        for (at, v) in [
            (offset_of!(EnginePage, version), VERSION),
            (offset_of!(EnginePage, capacity_frames), capacity.get()),
            (offset_of!(EnginePage, frame_bytes), format.frame_bytes()),
            (offset_of!(EnginePage, rate), format.rate()),
            (offset_of!(EnginePage, period_frames), period),
            (offset_of!(EnginePage, state), PLAYABLE),
            (offset_of!(EnginePage, magic), MAGIC),
        ] {
            p.engine.store32(at, v);
        }
        Ok(p)
    }

    pub fn set_meter(&mut self, line: Option<Line>) {
        self.meter = line;
    }

    /// The old event comes back, so that it is not closed on the mixing thread.
    pub fn set_event(&mut self, event: Event) -> Option<Event> {
        self.event.replace(event)
    }

    /// Tells the program and the service that this stream is over, because its device is gone.
    pub fn invalidate(&mut self) {
        self.engine.store32(offset_of!(EnginePage, state), INVALIDATED);
        self.signal();
    }
}

impl Port for StreamPort {
    fn written(&mut self) -> u64 {
        self.client.load64(offset_of!(ClientPage, counter))
    }

    fn copy(&mut self, offset: usize, out: &mut [u8]) {
        self.client.read(PAGE + offset, out);
    }

    fn store(&mut self, offset: usize, samples: &[u8]) {
        self.engine.write(PAGE + offset, samples);
    }

    fn publish(&mut self, s: Status) {
        if self.last == Some(s) {
            return;
        }
        self.last = Some(s);
        // odd first, then the values, then even: a reader that sees the same even number twice has values that belong together
        self.sequence = self.sequence.wrapping_add(1);
        self.engine.store32(offset_of!(EnginePage, sequence), self.sequence);
        fence(Ordering::SeqCst);
        self.engine.store64(offset_of!(EnginePage, played_frames), s.heard);
        self.engine.store64(offset_of!(EnginePage, played_qpc), s.time);
        self.engine.store64(offset_of!(EnginePage, lost_frames), s.lost);
        self.sequence = self.sequence.wrapping_add(1);
        self.engine.store32(offset_of!(EnginePage, sequence), self.sequence);
        self.engine.store64(offset_of!(EnginePage, counter), s.consumed);
        if s.faulted {
            self.engine.store32(offset_of!(EnginePage, state), FAULTED);
        }
    }

    fn meter(&mut self, peaks: &Volumes) {
        if let Some(m) = &self.meter {
            m.write(peaks);
        }
    }

    fn signal(&mut self) {
        if let Some(e) = &self.event {
            e.set();
        }
    }
}
