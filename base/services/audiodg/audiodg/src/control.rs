// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Requests of the audio service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! One request at a time, and every request gets its answer. The thread that mixes never sees the pipe.

use crate::endpoint::Endpoint;
use orosi_audio_proto::message::{answer_bytes, Answer, Command, Flow, HandleNumber, Request, StreamId, MESSAGE_BYTES};
use orosi_audio_win::handle::{Event, Handle};
use orosi_audio_win::pipe::{Pipe, Standard};
use orosi_audio_win::port::StreamPort;

/// Works until the service closes the pipe. An error means that the engine cannot go on.
pub fn serve() -> Result<(), String> {
    let requests = Pipe::standard(Standard::Input).map_err(|e| format!("no pipe for requests, error {}", e.0))?;
    let answers = Pipe::standard(Standard::Output).map_err(|e| format!("no pipe for answers, error {}", e.0))?;
    let mut endpoints = Endpoints::default();
    let mut message = [0; MESSAGE_BYTES];
    while requests.read(&mut message).map_err(|e| format!("reading a request failed, error {}", e.0))? {
        let r = Request::parse(&message).map_err(|e| format!("the service sent a request that is not valid ({e:?})"))?;
        let answer = endpoints.carry_out(r.command);
        answers.write(&answer_bytes(r.sequence, answer)).map_err(|e| format!("sending an answer failed, error {}", e.0))?;
    }
    Ok(())
}

/// More devices than any computer has. The service has its own, smaller limit.
const MOST: usize = 64;

#[derive(Default)]
struct Endpoints {
    open: Vec<Endpoint>,
    /// the highest number so far
    last: u32,
}

impl Endpoints {
    fn carry_out(&mut self, command: Command) -> Answer {
        match command {
            Command::OpenDevice { endpoint, period, pin, format } => {
                let pin = own(pin);
                if endpoint.get() <= self.last || self.open.len() >= MOST {
                    return Answer::WrongState;
                }
                self.last = endpoint.get();
                match Endpoint::open(endpoint, pin, format, period.get()) {
                    Ok(e) => {
                        let answer = Answer::Opened(e.work());
                        self.open.push(e);
                        answer
                    }
                    Err((answer, why)) => {
                        crate::report(crate::Kind::Error, crate::EVENT_ID_DEVICE, &format!("The audio engine could not use the playback device: {why}."));
                        answer
                    }
                }
            }
            Command::CloseDevice(number) => match self.open.iter().position(|e| e.number() == number) {
                Some(at) => self.open.swap_remove(at).end(),
                None => Answer::DeviceFailed,
            },
            Command::Open { stream, endpoint: number, flow, format, capacity, engine_section, client_section } => {
                // both are taken over first, so that they are closed whatever comes next
                let (engine, client) = (own(engine_section), own(client_section));
                if self.open.iter().any(|e| e.has(stream)) {
                    return Answer::WrongState;
                }
                let Some(endpoint) = self.open.iter_mut().find(|e| e.number() == number && flow != Flow::Capture) else { return Answer::DeviceFailed };
                match StreamPort::open(engine, client, format, capacity, endpoint.period_frames(), flow == Flow::Loopback) {
                    Ok(port) if flow == Flow::Loopback => endpoint.record(stream, port, format, capacity),
                    Ok(port) => endpoint.add(stream, port, format, capacity),
                    Err(_) => Answer::NoMemory,
                }
            }
            Command::Start(s) => self.of(s, |e| e.start(s)),
            Command::Stop(s) => self.of(s, |e| e.stop(s)),
            Command::Reset(s) => self.of(s, |e| e.reset(s)),
            Command::SetGain(s, gain) => self.of(s, |e| e.set_gain(s, gain)),
            Command::SetEvent(s, event) => {
                let event = Event::from_handle(own(event));
                self.of(s, |e| e.set_event(s, event))
            }
            Command::Close(s) => self.of(s, |e| e.close(s)),
        }
    }

    /// Asks the endpoint that this stream plays to.
    fn of(&mut self, stream: StreamId, ask: impl FnOnce(&mut Endpoint) -> Answer) -> Answer {
        self.open.iter_mut().find(|e| e.has(stream)).map_or(Answer::UnknownStream, ask)
    }
}

fn own(n: HandleNumber) -> Handle {
    // SAFETY: the service has made this handle for this process and for this one request.
    unsafe { Handle::from_number(n) }
}
