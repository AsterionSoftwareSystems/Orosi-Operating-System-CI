// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The mixing thread of one endpoint
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! The device wakes the mixing thread, and a timer does if the device does not. The thread takes orders between two
//! periods. It never waits for the other thread, and it frees nothing while it plays: streams and events go back in the reply.
//!
//! If the device fails, the thread stays and tells every program so. Other endpoints play on.

use orosi_audio_dsp::Refused;
use orosi_audio_engine::mixer::{Member, Mixer};
use orosi_audio_engine::output::{Next, Output};
use orosi_audio_engine::stream::Stream;
use orosi_audio_engine::tap::Tap;
use orosi_audio_engine::work::measure;
use orosi_audio_proto::format::Format;
use orosi_audio_proto::message::{Answer, EndpointId, StreamId};
use orosi_audio_win::handle::{Event, Handle};
use orosi_audio_win::pin::Pin;
use orosi_audio_win::port::StreamPort;
use orosi_audio_win::queue::{queue, Receiver, Sender};
use orosi_audio_win::thread::RealTime;
use orosi_audio_win::wait::{frequency, now, wait, Timer};
use std::num::NonZeroU32;
use std::sync::Arc;

/// The whole machine: 256 streams that hold 128 MB. The service has smaller limits for each user and program.
const MOST_STREAMS: usize = 256;
const MOST_BYTES: usize = 128 << 20;

enum Order {
    Add(StreamId, Member<StreamPort>),
    Start(StreamId),
    Stop(StreamId),
    Reset(StreamId),
    Gain(StreamId, f32),
    Event(StreamId, Event),
    Remove(StreamId),
    /// Stops the device, frees everything and ends the thread.
    End,
}

/// The answer, and what the other thread has to free.
struct Reply {
    answer: Answer,
    _stream: Option<Member<StreamPort>>,
    _event: Option<Event>,
}

pub struct Endpoint {
    number: EndpointId,
    device: Format,
    period: u32,
    work: NonZeroU32,
    streams: Vec<StreamId>,
    orders: Sender<Order>,
    replies: Receiver<Reply>,
    ordered: Arc<Event>,
    replied: Arc<Event>,
}

impl Endpoint {
    /// Takes over an open pin that plays `device`.
    pub fn open(number: EndpointId, pin: Handle, device: Format, period: u32) -> Result<Self, (Answer, String)> {
        let refused = |r| match r {
            Refused::Unsupported => (Answer::Unsupported, format!("the format {device:?} with a period of {period} frames does not fit")),
            Refused::NoMemory => (Answer::NoMemory, "there is no memory".into()),
        };
        let none = |what: &str| (Answer::NoMemory, format!("there is no {what}"));
        let pin = Pin::new(pin, device.frame_bytes(), period).map_err(|e| (Answer::DeviceFailed, format!("its driver gave no usable buffer, error {}", e.0)))?;
        let signal = pin.signal().handle().duplicate().map(Event::from_handle).map_err(|_| none("handle"))?;
        let mixer = Mixer::new(device, period, MOST_STREAMS, MOST_BYTES, true).map_err(refused)?;
        let work = measure(device, period, frequency(), now).map_err(refused)?;
        let output = Output::new(pin, mixer, frequency()).map_err(refused)?;
        let (orders, inbox) = queue(4).ok_or_else(|| none("memory"))?;
        let (outbox, replies) = queue(4).ok_or_else(|| none("memory"))?;
        let event = || Event::new().map(Arc::new).map_err(|_| none("event"));
        let (ordered, replied) = (event()?, event()?);
        let timer = Timer::new().map_err(|_| none("timer"))?;
        let thread = Thread { timer, signal, output, rate: u64::from(device.rate()), failed: false, inbox, outbox, ordered: ordered.clone(), replied: replied.clone() };
        std::thread::Builder::new().name("mix".into()).spawn(move || thread.run()).map_err(|_| none("thread"))?;
        Ok(Self { number, device, period, work, streams: Vec::new(), orders, replies, ordered, replied })
    }

    /// The number that the service uses for this endpoint.
    pub fn number(&self) -> EndpointId {
        self.number
    }

    /// How much this computer can mix in half a period.
    pub fn work(&self) -> NonZeroU32 {
        self.work
    }

    pub fn period_frames(&self) -> u32 {
        self.period
    }

    pub fn has(&self, id: StreamId) -> bool {
        self.streams.contains(&id)
    }

    pub fn add(&mut self, id: StreamId, port: StreamPort, format: Format, capacity: NonZeroU32) -> Answer {
        let stream = Stream::new(port, format, capacity, self.device, self.period);
        self.join(id, stream.map(|s| Box::new(s).into()))
    }

    /// The stream hears what this endpoint plays.
    pub fn record(&mut self, id: StreamId, port: StreamPort, format: Format, capacity: NonZeroU32) -> Answer {
        let tap = Tap::new(port, format, capacity, self.device, self.period);
        self.join(id, tap.map(|t| Box::new(t).into()))
    }

    fn join(&mut self, id: StreamId, member: Result<Member<StreamPort>, Refused>) -> Answer {
        let answer = match member {
            Ok(m) => self.ask(Order::Add(id, m)),
            Err(Refused::Unsupported) => Answer::Unsupported,
            Err(Refused::NoMemory) => Answer::NoMemory,
        };
        if answer == Answer::Done {
            self.streams.push(id);
        }
        answer
    }

    /// The device is free when this returns.
    pub fn end(mut self) -> Answer {
        self.ask(Order::End)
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
        self.streams.retain(|s| *s != id);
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
    /// the device has played a period
    signal: Event,
    output: Output<Pin, StreamPort>,
    rate: u64,
    failed: bool,
    inbox: Receiver<Order>,
    outbox: Sender<Reply>,
    ordered: Arc<Event>,
    replied: Arc<Event>,
}

impl Thread {
    fn run(mut self) {
        let _real_time = RealTime::begin();
        loop {
            while let Some(order) = self.inbox.take() {
                if let Order::End = order {
                    let Self { output, mut outbox, replied, .. } = self;
                    let gaps = output.gaps();
                    drop(output);
                    if gaps > 0 {
                        crate::report(crate::Kind::Information, crate::EVENT_ID_GAPS, &format!("The sound of the playback device had {gaps} gaps, because the audio engine did not get enough processor time."));
                    }
                    if outbox.put(Reply { answer: Answer::Done, _stream: None, _event: None }).is_ok() {
                        replied.set();
                    }
                    return;
                }
                let reply = if self.failed { refuse(self.output.mixer(), order) } else { carry_out(self.output.mixer(), order) };
                if self.outbox.put(reply).is_err() {
                    return;
                }
                self.replied.set();
            }
            let next = if self.failed { Ok(Next::Sleep) } else { self.output.turn(now) };
            let waited = match next {
                Ok(Next::Sleep) => {
                    while !wait(&self.ordered, u32::MAX) {}
                    Ok(())
                }
                Ok(Next::Again) => Ok(()),
                Ok(Next::Within(frames)) => self.timer.after(u64::from(frames) * 10_000_000 / self.rate).and_then(|()| self.timer.wait_or(&self.signal, &self.ordered)),
                Err(_) => {
                    self.fail();
                    Ok(())
                }
            };
            if waited.is_err() {
                self.fail();
            }
        }
    }

    /// Every program hears it now, and the service sees it when it next looks at the streams.
    fn fail(&mut self) {
        self.failed = true;
        self.output.mixer().each(|s| s.port().invalidate());
        self.output.halt();
    }
}

/// After the device has failed, streams can only be closed.
fn refuse(mixer: &mut Mixer<StreamPort>, order: Order) -> Reply {
    match order {
        Order::Add(_, stream) => Reply { answer: Answer::DeviceFailed, _stream: Some(stream), _event: None },
        Order::Event(_, event) => Reply { answer: Answer::DeviceFailed, _stream: None, _event: Some(event) },
        Order::Remove(_) => carry_out(mixer, order),
        _ => Reply { answer: Answer::DeviceFailed, _stream: None, _event: None },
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
        // handled by the thread itself
        Order::End => Some(false),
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
