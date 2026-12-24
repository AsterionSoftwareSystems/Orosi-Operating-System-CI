// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The streams of this program and its connection to the service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::playback::{hundred_nanoseconds, Playback, Problem};
use core::num::{NonZeroU32, NonZeroU64};
use orosi_audio_proto::format::{Format, MAX_BYTES};
use orosi_audio_proto::layout::most_frames;
use orosi_audio_win::calls::{device_name, Connection, Failed, Order};
use orosi_audio_win::handle::Event;
use orosi_audio_win::lock::Lock;
use orosi_audio_win::pages::ProgramPages;
use orosi_audio_win::wait::{frequency, milliseconds, now};

pub const NOT_STOPPED: i32 = 0x8889_0005_u32 as i32;
const INVALIDATED: i32 = 0x8889_0004_u32 as i32;
const TOO_LARGE: i32 = 0x8889_0006_u32 as i32;
const UNSUPPORTED: i32 = 0x8889_0008_u32 as i32;
const NOT_RUNNING: i32 = 0x8889_0010_u32 as i32;
const OUT_OF_MEMORY: i32 = 0x8007_000E_u32 as i32;
const INVALID_ARGUMENT: i32 = 0x8007_0057_u32 as i32;

struct Link {
    connection: Connection,
    /// Streams and devices that need it. The last one closes it.
    users: u32,
    number: u32,
}

struct Links {
    link: Option<Link>,
    last: u32,
}

/// One connection for the whole program. The lock is held during a call, so calls of several threads go one after the
/// other. Writing sound and asking for the position do not need it.
static LINKS: Lock<Links> = Lock::new(Links { link: None, last: 0 });

/// Connects if necessary. `f` runs again on a new connection if the service has been restarted.
fn join<T>(f: impl Fn(&Connection) -> Result<T, Failed>) -> Result<(u32, T), i32> {
    let mut links = LINKS.lock();
    loop {
        let fresh = links.link.is_none();
        if fresh {
            let connection = Connection::open().map_err(|e| if let Failed::Refused(r) = e { r } else { NOT_RUNNING })?;
            links.last = links.last.wrapping_add(1);
            links.link = Some(Link { connection, users: 0, number: links.last });
        }
        let Some(link) = &mut links.link else { return Err(NOT_RUNNING) };
        match f(&link.connection) {
            Ok(v) => {
                link.users = link.users.saturating_add(1);
                return Ok((link.number, v));
            }
            Err(e) => {
                if e == Failed::Lost || link.users == 0 {
                    links.link = None;
                }
                match e {
                    Failed::Refused(r) => return Err(r),
                    Failed::Lost if fresh => return Err(NOT_RUNNING),
                    Failed::Lost => {}
                }
            }
        }
    }
}

/// For a stream or device of connection `number`.
fn call(number: u32, f: impl FnOnce(&Connection) -> Result<(), Failed>) -> Result<(), i32> {
    let mut links = LINKS.lock();
    let Some(link) = links.link.as_ref().filter(|l| l.number == number) else { return Err(INVALIDATED) };
    match f(&link.connection) {
        Ok(()) => Ok(()),
        Err(Failed::Refused(r)) => Err(r),
        Err(Failed::Lost) => {
            links.link = None;
            Err(INVALIDATED)
        }
    }
}

fn leave(number: u32, f: impl FnOnce(&Connection) -> Result<(), Failed>) {
    let _ = call(number, f);
    let mut links = LINKS.lock();
    if let Some(link) = links.link.as_mut().filter(|l| l.number == number) {
        link.users = link.users.saturating_sub(1);
        if link.users == 0 {
            links.link = None;
        }
    }
}

fn problem(p: Problem) -> i32 {
    match p {
        Problem::Invalidated => INVALIDATED,
        Problem::TooMany => TOO_LARGE,
    }
}

pub struct Stream {
    id: NonZeroU64,
    link: u32,
    frame_bytes: usize,
    event: Event,
    /// Held during start, stop and reset, so that they happen one after the other.
    turn: Lock<()>,
    playback: Lock<Playback<ProgramPages>>,
}

impl Stream {
    /// `index` is the number of the device in wdmaud. The second value is the capacity in frames.
    pub fn open(index: u32, format: &[u8; MAX_BYTES], frames: u32) -> Result<(Self, u32), i32> {
        let frame_bytes = Format::parse(format).map_err(|_| UNSUPPORTED)?.frame_bytes();
        let capacity = NonZeroU32::new(frames.min(most_frames(frame_bytes))).ok_or(INVALID_ARGUMENT)?;
        let event = Event::new().map_err(|_| OUT_OF_MEMORY)?;
        let name = device_name(index).map_err(|_| INVALIDATED)?;
        let (link, (id, pages)) = join(|c| {
            let (id, pages) = c.open_stream(c.find(&name)?, format, frame_bytes, capacity)?;
            if let Err(e) = c.set_event(id, &event) {
                let _ = c.close(id);
                return Err(e);
            }
            Ok((id, pages))
        })?;
        let playback = Lock::new(Playback::new(pages, capacity, frame_bytes));
        Ok((Self { id, link, frame_bytes: frame_bytes as usize, event, turn: Lock::new(()), playback }, capacity.get()))
    }

    pub fn frame_bytes(&self) -> usize {
        self.frame_bytes
    }

    pub fn event(&self) -> &Event {
        &self.event
    }

    fn order(&self, order: Order) -> Result<(), i32> {
        let r = call(self.link, |c| c.order(self.id, order, 0));
        if r == Err(INVALIDATED) {
            self.playback.lock().lose();
        }
        r
    }

    pub fn start(&self) -> Result<(), i32> {
        let _turn = self.turn.lock();
        {
            let p = self.playback.lock();
            p.check().map_err(problem)?;
            if p.is_running() {
                return Err(NOT_STOPPED);
            }
        }
        self.order(Order::Start)?;
        self.playback.lock().started(milliseconds());
        Ok(())
    }

    /// Returns false if it did not run.
    pub fn stop(&self) -> Result<bool, i32> {
        let _turn = self.turn.lock();
        {
            let p = self.playback.lock();
            p.check().map_err(problem)?;
            if !p.is_running() {
                return Ok(false);
            }
        }
        self.order(Order::Stop)?;
        self.playback.lock().stopped();
        Ok(true)
    }

    pub fn reset(&self) -> Result<(), i32> {
        let _turn = self.turn.lock();
        {
            let p = self.playback.lock();
            p.check().map_err(problem)?;
            if p.is_running() {
                return Err(NOT_STOPPED);
            }
        }
        self.order(Order::Reset)?;
        self.playback.lock().was_reset();
        Ok(())
    }

    pub fn write(&self, samples: &[u8]) -> Result<(), i32> {
        self.playback.lock().write(samples).map_err(problem)
    }

    pub fn padding(&self) -> Result<u32, i32> {
        let quiet = self.playback.lock().is_quiet(milliseconds());
        if quiet {
            // changes nothing, but says whether the stream is still there
            let _ = call(self.link, |c| c.order(self.id, Order::Volume, 1f32.to_bits())).map_err(|_| self.playback.lock().lose());
        }
        self.playback.lock().padding().map_err(problem)
    }

    /// Frames, and the time that belongs to them in steps of 100 ns.
    pub fn position(&self) -> Result<(u64, u64), i32> {
        let (frames, time) = self.playback.lock().position().map_err(problem)?;
        Ok((frames, hundred_nanoseconds(if time == 0 { now() } else { time }, frequency())))
    }
}

impl Drop for Stream {
    fn drop(&mut self) {
        leave(self.link, |c| c.close(self.id));
    }
}

/// A device that this program uses alone. The program opens it itself.
pub struct Alone {
    device: NonZeroU32,
    link: u32,
}

impl Alone {
    pub fn take(index: u32) -> Result<Self, i32> {
        let name = device_name(index).map_err(|_| INVALIDATED)?;
        let (link, device) = join(|c| {
            let device = c.find(&name)?;
            c.take(device).map(|()| device)
        })?;
        Ok(Self { device, link })
    }
}

impl Drop for Alone {
    fn drop(&mut self) {
        leave(self.link, |c| c.give_back(self.device));
    }
}
