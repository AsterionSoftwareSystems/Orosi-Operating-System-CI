// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The hub together with the mixer: what counts as an engine that hangs
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Only the clock, the pages and the process are made up.

use orosi_audio_engine::{mixer::Mixer, stream::{Port, Status, Stream}};
use orosi_audio_proto::{format::Format, message::{Answer, Command, EndpointId, HandleNumber, StreamId}};
use orosi_audiosrv::{engine::Fault, hub::{progress, Device, Error, Host, Hub, Order}, limits::Who};
use std::{cell::Cell, num::NonZeroU32, rc::Rc};

const DEVICE: [u8; 16] = [3, 0, 2, 0, 0x80, 0xBB, 0, 0, 0, 0xDC, 5, 0, 8, 0, 32, 0];
const PERIOD: u32 = 480;

#[derive(Default)]
struct Page { written: Cell<u64>, status: Cell<Status>, invalid: Cell<bool> }
struct Side(Rc<Page>);
impl Port for Side {
    fn written(&mut self) -> u64 { self.0.written.get() }
    fn copy(&mut self, _: usize, out: &mut [u8]) { out.fill(0) }
    fn publish(&mut self, s: Status) { self.0.status.set(s) }
    fn signal(&mut self) {}
}

#[derive(Default)]
struct World { mixer: Option<Mixer<Side>>, made: Option<Rc<Page>>, started: u32 }
impl Host for World {
    type Engine = u32;
    type Stream = Rc<Page>;
    fn start(&mut self) -> Option<u32> {
        self.started += 1;
        self.mixer = Some(Mixer::new(Format::parse(&DEVICE).unwrap(), PERIOD, 256, 128 << 20, true).ok()?);
        Some(self.started)
    }
    fn ask(&mut self, _: &mut u32, c: Command) -> Result<Answer, Fault> {
        let m = self.mixer.as_mut().ok_or(Fault::Ended)?;
        let ok = match c {
            Command::Open { stream, format, capacity, .. } => {
                let s = Stream::new(Side(self.made.take().unwrap()), format, capacity, m.device(), PERIOD).ok().unwrap();
                m.add(stream, Box::new(s)).is_ok()
            }
            Command::Start(s) => m.get(s).unwrap().start(),
            Command::Stop(s) => m.get(s).unwrap().stop(),
            Command::Reset(s) => m.get(s).unwrap().reset(),
            Command::Close(s) => m.remove(s).is_some(),
            _ => true,
        };
        Ok(if ok { Answer::Done } else { Answer::WrongState })
    }
    fn end(&mut self, _: &u32) { self.mixer = None }
    fn ended(&mut self, _: &u32, _: u32) -> bool { self.mixer.is_none() }
    fn make(&mut self, _: usize) -> Option<Rc<Page>> { let p = Rc::new(Page::default()); self.made = Some(p.clone()); Some(p) }
    fn give(&mut self, _: &u32, _: &Rc<Page>) -> Option<(HandleNumber, HandleNumber)> { Some((NonZeroU32::MIN, NonZeroU32::MAX)) }
    fn give_event(&mut self, _: &u32, _: &Rc<Page>) -> Option<HandleNumber> { None }
    fn mark(&mut self, s: &Rc<Page>) -> Option<u64> {
        let v = s.status.get();
        (!v.faulted).then(|| progress(v.consumed, v.lost))
    }
    fn invalidate(&mut self, s: &Rc<Page>) { s.invalid.set(true) }
}

struct Run { hub: Hub<World>, ms: u64 }
impl Run {
    fn new() -> Self {
        Self { hub: Hub::new(World::default(), Device { id: EndpointId::MIN, format: Format::parse(&DEVICE).unwrap(), period: PERIOD }), ms: 1000 }
    }
    fn play(&mut self, process: u64) -> Result<Rc<Page>, Error> { self.start(process).map(|(_, p)| p) }
    fn start(&mut self, process: u64) -> Result<(StreamId, Rc<Page>), Error> {
        let who = Who { process, user: b"u", weak: true };
        let (id, p) = self.hub.open(who, Format::parse(&DEVICE).unwrap(), NonZeroU32::new(4800).unwrap(), self.ms)?;
        let p = p.clone();
        self.hub.order(process, id, Order::Start, self.ms)?;
        Ok((id, p))
    }
    /// The engine never misses a period. `feed` writes one period for the program, or not.
    fn pass(&mut self, ms: u64, mut feed: impl FnMut(u64)) {
        let mut out = vec![0; PERIOD as usize * 8];
        for t in (0..ms).step_by(10) {
            feed(t);
            self.ms += 10;
            if let Some(m) = &mut self.hub.host.mixer {
                let played = m.mixed().saturating_sub(960);
                m.period(&mut out, played, self.ms * 10_000);
            }
            if self.ms % 100 == 0 { self.hub.slice(self.ms) }
        }
    }
}
fn write(p: &Page) { p.written.set(p.status.get().consumed + 480) }

#[test]
fn control_a_program_that_writes_keeps_the_engine() {
    let mut r = Run::new();
    let p = r.play(1).unwrap();
    r.pass(10_000, |_| write(&p));
    assert!(!p.invalid.get());
    assert!(p.status.get().heard > 400_000);
}

#[test]
fn a_program_that_starts_and_writes_nothing_is_no_hang() {
    let mut r = Run::new();
    let p = r.play(1).unwrap();
    r.pass(10_000, |_| ());
    assert!(!p.invalid.get(), "a healthy engine was ended");
}

#[test]
fn a_program_that_pauses_without_stop_is_no_hang() {
    let mut r = Run::new();
    let p = r.play(1).unwrap();
    r.pass(10_000, |t| if t < 3000 { write(&p) });
    assert!(!p.invalid.get(), "a healthy engine was ended");
}

#[test]
fn control_an_engine_that_stands_still_is_ended() {
    let mut r = Run::new();
    let p = r.play(1).unwrap();
    r.pass(1000, |_| write(&p));
    for _ in 0..25 { r.ms += 100; r.hub.slice(r.ms) } // no period is mixed
    assert!(p.invalid.get());
}

#[test]
fn one_program_cannot_take_the_sound_from_the_others() {
    let mut r = Run::new();
    // 60 seconds; the program closes a dead stream and opens the next one
    let mut mine: Option<(StreamId, Rc<Page>)> = None;
    for _ in 0..120 {
        if let Some((id, _)) = mine.take_if(|m| m.1.invalid.get()) { r.hub.close(1, id, r.ms).unwrap(); }
        if mine.is_none() { mine = r.start(1).ok(); }
        r.pass(500, |_| ());
    }
    let (started, other) = (r.hub.host.started, r.play(2).map(|_| ()));
    assert_eq!((started, other), (1, Ok(())), "engines started, and what another program gets");
}

#[test]
fn a_program_that_always_begins_again_is_no_hang() {
    for close in [false, true] {
        let mut r = Run::new();
        let (mut id, mut p) = r.start(1).unwrap();
        for _ in 0..200 {
            r.pass(90, |_| ());
            // the watchdog looks directly after the orders, when the values are 0 again
            if close {
                r.hub.close(1, id, r.ms).unwrap();
                (id, p) = r.start(1).unwrap();
            } else {
                for o in [Order::Stop, Order::Reset, Order::Start] { r.hub.order(1, id, o, r.ms).unwrap() }
                p.status.set(Status::default());
            }
            r.ms += 10;
            r.hub.slice(r.ms);
        }
        assert!(!p.invalid.get(), "a healthy engine was ended, close {close}");
    }
}
