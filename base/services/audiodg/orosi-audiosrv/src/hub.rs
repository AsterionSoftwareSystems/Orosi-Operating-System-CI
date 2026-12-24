// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     What the service knows about streams and the engine
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! One thread owns the hub and does everything here, one request after the other. Every wait inside is bounded, so the
//! same thread also watches the engine: `slice` is called ten times a second.
//!
//! An entry stays until its program closes the stream or ends, also when the engine is gone. So a program cannot get
//! more than its share by making the engine fail.

use crate::engine::Fault;
use crate::limits::{Full, Limits, Use, Who, STREAMS, STREAM_SHARES};
use crate::times::{Failures, Watch};
use core::num::{NonZeroU32, NonZeroU64};
use orosi_audio_engine::stream::most_bytes;
use orosi_audio_proto::format::Format;
use orosi_audio_proto::layout::{section_bytes, PAGE};
use orosi_audio_proto::message::{Answer, Command, EndpointId, Flow, HandleNumber, StreamId};

/// Without a stream for this long, the engine ends.
const IDLE: u64 = 60_000;
/// An engine that was told to end gets this long before a program hears that there is none.
const END: u32 = 500;

/// Everything that touches the system. The tests have their own.
pub trait Host {
    type Engine;
    type Stream;
    fn start(&mut self) -> Option<Self::Engine>;
    fn ask(&mut self, engine: &mut Self::Engine, command: Command) -> Result<Answer, Fault>;
    fn end(&mut self, engine: &Self::Engine);
    fn ended(&mut self, engine: &Self::Engine, ms: u32) -> bool;
    /// Makes both sections: one page that the engine writes, and this many bytes that the program writes.
    fn make(&mut self, bytes: usize) -> Option<Self::Stream>;
    /// Handles for the engine: the section it writes, and the section it reads.
    fn give(&mut self, engine: &Self::Engine, stream: &Self::Stream) -> Option<(HandleNumber, HandleNumber)>;
    fn give_event(&mut self, engine: &Self::Engine, stream: &Self::Stream) -> Option<HandleNumber>;
    /// `progress` of the stream. `None` if the engine has stopped it because of a bad counter.
    fn mark(&mut self, stream: &Self::Stream) -> Option<u64>;
    /// Tells the program that the stream is dead.
    fn invalidate(&mut self, stream: &Self::Stream);
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Error {
    /// No room for one more stream.
    Streams,
    Memory,
    /// There is no engine now.
    NotRunning,
    /// The engine or the device of this stream is gone. The program has to open a new one.
    Invalidated,
    Unsupported,
    WrongState,
    /// The caller has no such stream.
    Unknown,
    BadRequest,
}

/// A value that changes in every period in which a stream runs: the engine takes frames from it, or it counts lost ones.
/// The time of the last sound would not do, because a stream without sound is no hang.
pub fn progress(consumed: u64, lost: u64) -> u64 {
    consumed.wrapping_add(lost)
}

/// What a program can ask for its own stream.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Order {
    Start,
    Stop,
    Reset,
    Gain(f32),
    /// The host has put the event into the stream.
    Event,
}

/// The endpoint that streams play to.
#[derive(Clone, Copy, Debug)]
pub struct Device {
    pub id: EndpointId,
    pub format: Format,
    pub period: u32,
}

struct Entry<S> {
    id: StreamId,
    process: u64,
    alive: bool,
    running: bool,
    /// starts anew when the stream starts, so that a program cannot make a healthy engine look like one that hangs
    watch: Watch,
    stream: S,
}

pub struct Hub<H: Host> {
    pub host: H,
    device: Device,
    engine: Option<H::Engine>,
    /// told to end, maybe not gone yet
    old: Option<H::Engine>,
    streams: [Option<Entry<H::Stream>>; STREAMS],
    limits: Limits<STREAMS>,
    failures: Failures,
    last: u64,
    idle_since: u64,
}

impl<H: Host> Hub<H> {
    pub fn new(host: H, device: Device) -> Self {
        Self {
            host,
            device,
            engine: None,
            old: None,
            streams: [const { None }; STREAMS],
            limits: Limits::new(&STREAM_SHARES),
            failures: Failures::default(),
            last: 0,
            idle_since: 0,
        }
    }

    /// `now` is in milliseconds and never goes back.
    pub fn open(&mut self, who: Who, format: Format, capacity: NonZeroU32, now: u64) -> Result<(StreamId, &H::Stream), Error> {
        let bytes = section_bytes(capacity.get(), format.frame_bytes()).ok_or(Error::Memory)?;
        let id = self.last.checked_add(1).and_then(NonZeroU64::new).ok_or(Error::Streams)?;
        let uses = Use { shared: (bytes as u64).saturating_add(PAGE as u64), engine: most_bytes(format, self.device.format, self.device.period) };
        self.limits.take(id.get(), who, uses).map_err(|full| match full {
            Full::Count => Error::Streams,
            Full::Memory => Error::Memory,
        })?;
        self.last = id.get();
        let made = self.open_counted(who, id, format, capacity, bytes, now);
        if made.is_err() {
            self.limits.give_back(id.get());
            self.rest(now);
        }
        made?;
        Ok((id, self.stream(who.process, id)?))
    }

    fn open_counted(&mut self, who: Who, id: StreamId, format: Format, capacity: NonZeroU32, bytes: usize, now: u64) -> Result<(), Error> {
        self.run(now)?;
        let stream = self.host.make(bytes).ok_or(Error::Memory)?;
        let engine = self.engine.as_ref().ok_or(Error::NotRunning)?;
        let Some((engine_section, client_section)) = self.host.give(engine, &stream) else {
            // one of the two may be there already, and nobody would close it
            self.lost(now, true);
            return Err(Error::Invalidated);
        };
        let command = Command::Open { stream: id, endpoint: self.device.id, flow: Flow::Playback, format, capacity, engine_section, client_section };
        self.ask(command, now)?;
        let place = self.streams.iter_mut().find(|e| e.is_none()).ok_or(Error::Streams)?;
        *place = Some(Entry { id, process: who.process, alive: true, running: false, watch: Watch::default(), stream });
        Ok(())
    }

    pub fn order(&mut self, process: u64, id: StreamId, order: Order, now: u64) -> Result<(), Error> {
        let entry = self.streams.iter().flatten().find(|e| e.id == id && e.process == process).ok_or(Error::Unknown)?;
        if !entry.alive {
            return Err(Error::Invalidated);
        }
        let command = match order {
            Order::Start => Command::Start(id),
            Order::Stop => Command::Stop(id),
            Order::Reset => Command::Reset(id),
            Order::Gain(g) if (0.0..=1.0).contains(&g) => Command::SetGain(id, g),
            Order::Gain(_) => return Err(Error::BadRequest),
            Order::Event => {
                let engine = self.engine.as_ref().ok_or(Error::Invalidated)?;
                Command::SetEvent(id, self.host.give_event(engine, &entry.stream).ok_or(Error::Memory)?)
            }
        };
        self.ask(command, now)?;
        if let (Some(e), Order::Start | Order::Stop) = (self.find_mut(process, id), order) {
            e.running = order == Order::Start;
            e.watch = Watch::default();
        }
        Ok(())
    }

    pub fn close(&mut self, process: u64, id: StreamId, now: u64) -> Result<(), Error> {
        let e = self.streams.iter_mut().find(|e| e.as_ref().is_some_and(|e| e.id == id && e.process == process)).and_then(Option::take).ok_or(Error::Unknown)?;
        self.limits.give_back(id.get());
        if e.alive {
            // a fault here is the engine's, and the stream is gone in any case
            let _ = self.ask(Command::Close(id), now);
        }
        self.rest(now);
        Ok(())
    }

    /// The program has ended, or its connection is gone.
    pub fn gone(&mut self, process: u64, now: u64) {
        while let Some(id) = self.streams.iter().flatten().find(|e| e.process == process).map(|e| e.id) {
            let _ = self.close(process, id, now);
        }
    }

    /// Ten times a second.
    pub fn slice(&mut self, now: u64) {
        if self.old.as_ref().is_some_and(|e| self.host.ended(e, 0)) {
            self.old = None;
        }
        let Some(engine) = &self.engine else { return };
        if self.host.ended(engine, 0) {
            return self.lost(now, true);
        }
        let (mut any, mut hangs) = (false, false);
        for e in self.streams.iter_mut().flatten().filter(|e| e.alive) {
            any = true;
            if e.running {
                hangs |= e.watch.slice(self.host.mark(&e.stream));
            }
        }
        if hangs {
            self.lost(now, true);
        } else if !any && now.saturating_sub(self.idle_since) >= IDLE {
            self.lost(now, false);
        }
    }

    /// Ends everything, when the service stops.
    pub fn stop(&mut self, now: u64) {
        self.lost(now, false);
    }

    /// The stream, if it belongs to this process.
    pub fn stream(&self, process: u64, id: StreamId) -> Result<&H::Stream, Error> {
        self.streams.iter().flatten().find(|e| e.id == id && e.process == process).map(|e| &e.stream).ok_or(Error::Unknown)
    }

    pub fn stream_mut(&mut self, process: u64, id: StreamId) -> Result<&mut H::Stream, Error> {
        self.find_mut(process, id).map(|e| &mut e.stream).ok_or(Error::Unknown)
    }

    fn find_mut(&mut self, process: u64, id: StreamId) -> Option<&mut Entry<H::Stream>> {
        self.streams.iter_mut().flatten().find(|e| e.id == id && e.process == process)
    }

    /// Makes sure that there is an engine.
    fn run(&mut self, now: u64) -> Result<(), Error> {
        if self.engine.as_ref().is_some_and(|e| self.host.ended(e, 0)) {
            self.lost(now, true);
        }
        if self.engine.is_some() {
            return Ok(());
        }
        if now < self.failures.next_start(now) {
            return Err(Error::NotRunning);
        }
        if let Some(old) = &self.old {
            if !self.host.ended(old, END) {
                return Err(Error::NotRunning);
            }
            self.old = None;
        }
        self.engine = self.host.start();
        self.idle_since = now;
        if self.engine.is_none() {
            self.failures.add(now);
            return Err(Error::NotRunning);
        }
        Ok(())
    }

    fn ask(&mut self, command: Command, now: u64) -> Result<(), Error> {
        let engine = self.engine.as_mut().ok_or(Error::Invalidated)?;
        match self.host.ask(engine, command) {
            Ok(Answer::Done) => Ok(()),
            Ok(Answer::WrongState) => Err(Error::WrongState),
            Ok(Answer::NoMemory) => Err(Error::Memory),
            Ok(Answer::DeviceFailed) => Err(Error::Invalidated),
            Ok(Answer::Unsupported) => Err(Error::Unsupported),
            // the service only asks about streams that the engine has confirmed
            Ok(Answer::UnknownStream) | Err(_) => {
                self.lost(now, true);
                Err(Error::Invalidated)
            }
        }
    }

    fn lost(&mut self, now: u64, failure: bool) {
        let Some(engine) = self.engine.take() else { return };
        self.host.end(&engine);
        self.old = Some(engine);
        if failure {
            self.failures.add(now);
        }
        for e in self.streams.iter_mut().flatten().filter(|e| e.alive) {
            (e.alive, e.running) = (false, false);
            self.host.invalidate(&e.stream);
        }
    }

    /// Remembers since when nothing plays.
    fn rest(&mut self, now: u64) {
        if !self.streams.iter().flatten().any(|e| e.alive) {
            self.idle_since = now;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::vec::Vec;

    #[derive(Default)]
    struct Fake {
        started: u32,
        refuse_start: bool,
        dead: Vec<u32>,
        /// engines that were told to end and do not
        stuck: bool,
        commands: Vec<Command>,
        next: Option<Result<Answer, Fault>>,
        mark: Option<u64>,
        invalidated: Vec<u32>,
        made: u32,
        no_handles: bool,
    }

    impl Host for Fake {
        type Engine = u32;
        type Stream = u32;
        fn start(&mut self) -> Option<u32> {
            self.started += 1;
            (!self.refuse_start).then_some(self.started)
        }
        fn ask(&mut self, engine: &mut u32, command: Command) -> Result<Answer, Fault> {
            assert!(!self.dead.contains(engine), "a dead engine was asked");
            self.commands.push(command);
            self.next.take().unwrap_or(Ok(Answer::Done))
        }
        fn end(&mut self, engine: &u32) {
            if !self.stuck {
                self.dead.push(*engine);
            }
        }
        fn ended(&mut self, engine: &u32, _: u32) -> bool {
            self.dead.contains(engine)
        }
        fn make(&mut self, _: usize) -> Option<u32> {
            self.made += 1;
            Some(self.made)
        }
        fn give(&mut self, _: &u32, _: &u32) -> Option<(HandleNumber, HandleNumber)> {
            (!self.no_handles).then_some((NonZeroU32::MIN, NonZeroU32::MAX))
        }
        fn give_event(&mut self, _: &u32, _: &u32) -> Option<HandleNumber> {
            Some(NonZeroU32::MIN)
        }
        fn mark(&mut self, _: &u32) -> Option<u64> {
            self.mark
        }
        fn invalidate(&mut self, s: &u32) {
            self.invalidated.push(*s);
        }
    }

    const PCM: [u8; 16] = [1, 0, 2, 0, 0x80, 0xBB, 0, 0, 0, 0xEE, 2, 0, 4, 0, 16, 0];
    const A: Who = Who { process: 1, user: b"a", weak: false };
    const B: Who = Who { process: 2, user: b"b", weak: false };

    fn hub() -> Hub<Fake> {
        let format = Format::parse(&PCM).unwrap();
        Hub::new(Fake::default(), Device { id: NonZeroU32::MIN, format, period: 480 })
    }

    fn open(h: &mut Hub<Fake>, who: Who, now: u64) -> Result<StreamId, Error> {
        h.open(who, Format::parse(&PCM).unwrap(), NonZeroU32::new(4800).unwrap(), now).map(|(id, _)| id)
    }

    #[test]
    fn a_stream_lives_and_ends() {
        let mut h = hub();
        let id = open(&mut h, A, 0).unwrap();
        for o in [Order::Event, Order::Gain(0.5), Order::Start, Order::Stop, Order::Reset] {
            assert_eq!(h.order(1, id, o, 0), Ok(()));
        }
        assert_eq!(h.close(1, id, 0), Ok(()));
        assert_eq!(h.host.commands.len(), 7);
        assert_eq!(h.close(1, id, 0), Err(Error::Unknown));
        assert_eq!(h.host.started, 1);
    }

    #[test]
    fn streams_of_others_do_not_exist() {
        let mut h = hub();
        let id = open(&mut h, A, 0).unwrap();
        let n = h.host.commands.len();
        assert_eq!(h.order(2, id, Order::Start, 0), Err(Error::Unknown));
        assert_eq!(h.close(2, id, 0), Err(Error::Unknown));
        assert!(h.stream(2, id).is_err() && h.stream(1, id).is_ok());
        assert_eq!(h.host.commands.len(), n, "the engine heard nothing of it");
    }

    #[test]
    fn bad_volumes_stay_here() {
        let mut h = hub();
        let id = open(&mut h, A, 0).unwrap();
        for g in [f32::NAN, -0.1, 1.1, f32::INFINITY] {
            assert_eq!(h.order(1, id, Order::Gain(g), 0), Err(Error::BadRequest));
        }
        assert_eq!(h.host.commands.len(), 1);
    }

    #[test]
    fn a_refused_open_costs_nothing() {
        let mut h = hub();
        for (answer, error) in [(Answer::NoMemory, Error::Memory), (Answer::Unsupported, Error::Unsupported), (Answer::DeviceFailed, Error::Invalidated)] {
            for _ in 0..300 {
                h.host.next = Some(Ok(answer));
                assert_eq!(open(&mut h, A, 0), Err(error));
            }
        }
        assert_eq!((0..100).filter(|_| open(&mut h, A, 0).is_ok()).count(), 64);
        assert_eq!(open(&mut h, A, 0), Err(Error::Streams));
        assert_eq!(h.host.started, 1);
    }

    #[test]
    fn a_hang_ends_the_engine_for_all_and_the_next_one_waits() {
        let mut h = hub();
        let (a, b) = (open(&mut h, A, 1000).unwrap(), open(&mut h, B, 1000).unwrap());
        h.host.next = Some(Err(Fault::Hangs));
        assert_eq!(h.order(1, a, Order::Start, 1000), Err(Error::Invalidated));
        assert_eq!(h.host.invalidated, [1, 2]);
        assert_eq!(h.order(2, b, Order::Start, 1000), Err(Error::Invalidated));
        assert_eq!(open(&mut h, B, 1100), Err(Error::NotRunning));
        let c = open(&mut h, B, 1250).unwrap();
        assert_eq!(h.host.started, 2);
        assert_eq!(h.order(2, c, Order::Start, 1250), Ok(()));
        let n = h.host.commands.len();
        assert_eq!(h.close(2, b, 1300), Ok(()), "the dead one can be closed");
        assert_eq!(h.host.commands.len(), n, "without the engine");
    }

    #[test]
    fn dead_streams_still_count() {
        let mut h = hub();
        while open(&mut h, A, 0).is_ok() {}
        h.host.dead.push(1);
        h.slice(100);
        assert_eq!(h.host.invalidated.len(), 64);
        assert_eq!(open(&mut h, A, 1000), Err(Error::Streams));
        h.gone(1, 1000);
        assert!(open(&mut h, A, 1000).is_ok());
    }

    #[test]
    fn handles_that_cannot_be_given_end_the_engine() {
        let mut h = hub();
        h.host.no_handles = true;
        assert_eq!(open(&mut h, A, 0), Err(Error::Invalidated));
        assert_eq!(h.host.dead, [1]);
    }

    #[test]
    fn no_progress() {
        let mut h = hub();
        let id = open(&mut h, A, 0).unwrap();
        for i in 0..100 {
            h.slice(i * 100);
        }
        assert!(h.host.dead.is_empty(), "nothing runs");
        h.order(1, id, Order::Start, 0).unwrap();
        for i in 0..100 {
            h.host.mark = Some(i);
            h.slice(i * 100);
        }
        assert!(h.host.dead.is_empty(), "it plays");
        for i in 0..19 {
            h.slice(10_000 + i * 100);
        }
        assert!(h.host.dead.is_empty());
        h.slice(12_000);
        assert_eq!(h.host.dead, [1]);
    }

    #[test]
    fn a_program_with_a_bad_counter_is_no_hang() {
        let mut h = hub();
        let id = open(&mut h, A, 0).unwrap();
        h.order(1, id, Order::Start, 0).unwrap();
        for i in 0..1000 {
            h.slice(i * 100);
        }
        assert!(h.host.dead.is_empty());
    }

    #[test]
    fn idle_end_is_no_failure() {
        let mut h = hub();
        let id = open(&mut h, A, 0).unwrap();
        h.slice(500_000);
        assert!(h.host.dead.is_empty(), "a stopped stream keeps the engine");
        h.close(1, id, 500_000).unwrap();
        h.slice(559_999);
        assert!(h.host.dead.is_empty());
        h.slice(560_000);
        assert_eq!(h.host.dead, [1]);
        assert!(open(&mut h, A, 560_000).is_ok(), "no delay");
        assert_eq!(h.host.started, 2);
    }

    #[test]
    fn no_second_engine_beside_the_first() {
        let mut h = hub();
        let id = open(&mut h, A, 0).unwrap();
        h.host.stuck = true;
        h.host.next = Some(Err(Fault::Hangs));
        assert_eq!(h.order(1, id, Order::Start, 0), Err(Error::Invalidated));
        assert_eq!(open(&mut h, A, 10_000), Err(Error::NotRunning));
        assert_eq!(h.host.started, 1);
        h.host.dead.push(1);
        assert!(open(&mut h, A, 10_000).is_ok());
    }

    #[test]
    fn an_engine_that_cannot_start() {
        let mut h = hub();
        h.host.refuse_start = true;
        for now in 0..60_000 {
            assert_eq!(open(&mut h, A, now), Err(Error::NotRunning));
        }
        assert_eq!(h.host.started, 5, "0, 0.25, 1.25, 5.25 and 20.25 s");
        h.host.refuse_start = false;
        assert!(open(&mut h, A, 700_000).is_ok());
    }
}
