// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The mixing thread of one endpoint
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Until the engine opens devices (stage D), the endpoint plays against the performance counter: streams are read, mixed
//! and get their position, and nothing is heard.
//!
//! The mixing thread takes orders between two periods. It never waits for the other thread, and it frees nothing: streams
//! and events go back in the reply.

use orosi_audio_dsp::Refused;
use orosi_audio_engine::mixer::Mixer;
use orosi_audio_engine::stream::Stream;
use orosi_audio_proto::format::Format;
use orosi_audio_proto::message::{Answer, EndpointId, StreamId};
use orosi_audio_win::handle::Event;
use orosi_audio_win::port::StreamPort;
use orosi_audio_win::queue::{queue, Receiver, Sender};
use orosi_audio_win::wait::{frequency, now, wait, Timer};
use std::num::NonZeroU32;
use std::sync::Arc;

/// 48 kHz, two channels, 32-bit float.
const DEVICE: [u8; 16] = [3, 0, 2, 0, 0x80, 0xBB, 0, 0, 0, 0xDC, 5, 0, 8, 0, 32, 0];
const PERIOD: u32 = 480;
/// The whole machine: 256 streams that hold 128 MB. The service has smaller limits for each user and program.
const MOST_STREAMS: usize = 256;
const MOST_BYTES: usize = 128 << 20;
/// Periods that are mixed ahead of the sound.
const AHEAD: u64 = 2;

type Playback = Box<Stream<StreamPort>>;

enum Order {
    Add(StreamId, Playback),
    Start(StreamId),
    Stop(StreamId),
    Reset(StreamId),
    Gain(StreamId, f32),
    Event(StreamId, Event),
    Remove(StreamId),
}

/// The answer, and what the other thread has to free.
struct Reply {
    answer: Answer,
    _stream: Option<Playback>,
    _event: Option<Event>,
}

pub struct Endpoint {
    device: Format,
    orders: Sender<Order>,
    replies: Receiver<Reply>,
    ordered: Arc<Event>,
    replied: Arc<Event>,
}

impl Endpoint {
    pub fn open() -> Result<Self, String> {
        let device = Format::parse(&DEVICE).map_err(|e| format!("{e:?}"))?;
        let mixer = Mixer::new(device, PERIOD, MOST_STREAMS, MOST_BYTES, true).map_err(|e| format!("{e:?}"))?;
        let (orders, inbox) = queue(4).ok_or("no memory")?;
        let (outbox, replies) = queue(4).ok_or("no memory")?;
        let event = || Event::new().map(Arc::new).map_err(|e| format!("no event, error {}", e.0));
        let (ordered, replied) = (event()?, event()?);
        let thread = Thread {
            timer: Timer::new().map_err(|e| format!("no timer, error {}", e.0))?,
            out: vec![0; PERIOD as usize * device.frame_bytes() as usize],
            mixer,
            inbox,
            outbox,
            ordered: ordered.clone(),
            replied: replied.clone(),
        };
        std::thread::Builder::new().name("mix".into()).spawn(move || thread.run()).map_err(|e| format!("no thread: {e}"))?;
        Ok(Self { device, orders, replies, ordered, replied })
    }

    /// The number that the service uses for this endpoint.
    pub fn number(&self) -> EndpointId {
        EndpointId::MIN
    }

    pub fn period_frames(&self) -> u32 {
        PERIOD
    }

    pub fn add(&mut self, id: StreamId, port: StreamPort, format: Format, capacity: NonZeroU32) -> Answer {
        match Stream::new(port, format, capacity, self.device, PERIOD) {
            Ok(s) => self.ask(Order::Add(id, Box::new(s))),
            Err(Refused::Unsupported) => Answer::Unsupported,
            Err(Refused::NoMemory) => Answer::NoMemory,
        }
    }

    pub fn start(&mut self, id: StreamId) -> Answer {
        self.ask(Order::Start(id))
    }

    pub fn stop(&mut self, id: StreamId) -> Answer {
        self.ask(Order::Stop(id))
    }

    pub fn reset(&mut self, id: StreamId) -> Answer {
        self.ask(Order::Reset(id))
    }

    pub fn set_gain(&mut self, id: StreamId, gain: f32) -> Answer {
        self.ask(Order::Gain(id, gain))
    }

    pub fn set_event(&mut self, id: StreamId, event: Event) -> Answer {
        self.ask(Order::Event(id, event))
    }

    pub fn close(&mut self, id: StreamId) -> Answer {
        self.ask(Order::Remove(id))
    }

    /// Hands the order over and waits. If the mixing thread hangs, so does this one, and the service ends the engine.
    fn ask(&mut self, order: Order) -> Answer {
        if self.orders.put(order).is_err() {
            return Answer::DeviceFailed;
        }
        self.ordered.set();
        loop {
            if let Some(r) = self.replies.take() {
                return r.answer;
            }
            wait(&self.replied, 1000);
        }
    }
}

struct Thread {
    timer: Timer,
    out: Vec<u8>,
    mixer: Mixer<StreamPort>,
    inbox: Receiver<Order>,
    outbox: Sender<Reply>,
    ordered: Arc<Event>,
    replied: Arc<Event>,
}

impl Thread {
    fn run(mut self) {
        let clock = Clock { steps: frequency(), rate: u64::from(self.mixer.device().rate()) };
        let ahead = AHEAD * u64::from(PERIOD);
        let mut start = now();
        loop {
            let slept = self.mixer.is_empty();
            while let Some(order) = self.inbox.take() {
                let reply = carry_out(&mut self.mixer, order);
                if self.outbox.put(reply).is_err() {
                    return;
                }
                self.replied.set();
            }
            if self.mixer.is_empty() {
                while !wait(&self.ordered, u32::MAX) {}
                continue;
            }
            let time = now();
            let mut played = clock.frames(time.wrapping_sub(start));
            // after a pause (no stream, sleep of the computer, a debugger) the sound goes on where it was
            if slept || played > self.mixer.mixed() + clock.rate {
                played = self.mixer.mixed();
                start = time.wrapping_sub(clock.time(played));
            }
            while self.mixer.mixed() < played + ahead {
                self.mixer.period(&mut self.out, played.min(self.mixer.mixed()), time);
            }
            let left = self.mixer.mixed() - ahead + 1 - played.min(self.mixer.mixed() - ahead);
            if self.timer.after(left * 10_000_000 / clock.rate).and_then(|()| self.timer.wait_or(&self.ordered)).is_err() {
                return;
            }
        }
    }
}

struct Clock {
    /// steps of the counter per second
    steps: u64,
    rate: u64,
}

impl Clock {
    fn frames(&self, steps: u64) -> u64 {
        (u128::from(steps) * u128::from(self.rate) / u128::from(self.steps)) as u64
    }

    fn time(&self, frames: u64) -> u64 {
        (u128::from(frames) * u128::from(self.steps) / u128::from(self.rate)) as u64
    }
}

fn carry_out(mixer: &mut Mixer<StreamPort>, order: Order) -> Reply {
    let mut reply = Reply { answer: Answer::Done, _stream: None, _event: None };
    let known = match order {
        Order::Add(id, stream) => {
            if let Err(back) = mixer.add(id, stream) {
                reply.answer = if mixer.get(id).is_some() { Answer::WrongState } else { Answer::NoMemory };
                reply._stream = Some(back);
            }
            return reply;
        }
        Order::Remove(id) => {
            reply._stream = mixer.remove(id);
            reply._stream.is_some().then_some(true)
        }
        Order::Event(id, event) => match mixer.get(id) {
            Some(s) => {
                reply._event = s.port().set_event(event);
                Some(true)
            }
            None => {
                reply._event = Some(event);
                None
            }
        },
        Order::Start(id) => mixer.get(id).map(|s| s.start()),
        Order::Stop(id) => mixer.get(id).map(|s| s.stop()),
        Order::Reset(id) => mixer.get(id).map(|s| s.reset()),
        Order::Gain(id, gain) => mixer.get(id).map(|s| s.set_gain(gain)),
    };
    reply.answer = match known {
        Some(true) => Answer::Done,
        Some(false) => Answer::WrongState,
        None => Answer::UnknownStream,
    };
    reply
}
