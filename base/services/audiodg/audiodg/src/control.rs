// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Requests of the audio service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! One request at a time, and every request gets its answer. The thread that mixes never sees the pipe.

use crate::endpoint::Endpoint;
use crate::Exit;
use orosi_audio_engine::mixer::Place;
use orosi_audio_proto::message::{answer_bytes, Answer, Command, EndpointId, Flow, HandleNumber, Request, StreamId, MESSAGE_BYTES};
use orosi_audio_win::handle::{Event, Handle};
use orosi_audio_win::levels::{Levels, Owner};
use orosi_audio_win::pipe::Pipe;
use orosi_audio_win::port::StreamPort;
use std::sync::Arc;
use std::thread::JoinHandle;

/// Works until the service closes the pipe. An error means that the engine cannot go on.
pub fn serve(requests: &Pipe, answers: &Pipe) -> Result<(), Exit> {
    let mut endpoints = Endpoints::default();
    let mut message = [0; MESSAGE_BYTES];
    while requests.read(&mut message).map_err(|_| Exit::Reading)? {
        let r = Request::parse(&message).map_err(|_| Exit::BadRequest)?;
        let answer = endpoints.carry_out(r.command);
        answers.write(&answer_bytes(r.sequence, answer)).map_err(|_| Exit::Answering)?;
    }
    Ok(())
}

/// More devices than any computer has. The service has its own, smaller limit.
const MOST: usize = 64;

/// Opening and closing wait for the driver, so they have threads of their own.
enum Device {
    Opening(JoinHandle<Result<Endpoint, Answer>>),
    Open(Endpoint),
    /// The mixing thread, which counts the gaps.
    Closing(JoinHandle<u32>),
}

#[derive(Default)]
struct Endpoints {
    devices: Vec<(EndpointId, Device)>,
    /// the highest number so far
    last: u32,
    levels: Option<Arc<Levels>>,
}

impl Endpoints {
    fn carry_out(&mut self, command: Command) -> Answer {
        match command {
            Command::OpenDevice { endpoint, period, pin, format } => {
                let pin = own(pin);
                if endpoint.get() <= self.last || self.devices.len() >= MOST {
                    return Answer::WrongState;
                }
                self.last = endpoint.get();
                let meter = self.levels.as_ref().and_then(|l| l.line(Owner::Device(endpoint.get()), format.channels()));
                match std::thread::Builder::new().name("open".into()).spawn(move || Endpoint::open(pin, format, period.get(), meter)) {
                    Ok(thread) => {
                        self.devices.push((endpoint, Device::Opening(thread)));
                        Answer::Done
                    }
                    Err(_) => Answer::NoMemory,
                }
            }
            Command::CloseDevice(number) => match self.take(number) {
                Some(Device::Open(e)) => {
                    self.devices.push((number, Device::Closing(e.end())));
                    Answer::Done
                }
                other => {
                    self.devices.extend(other.map(|d| (number, d)));
                    Answer::WrongState
                }
            },
            Command::LookDevice(number) => match self.take(number) {
                Some(d) => {
                    let (device, answer) = look(d);
                    self.devices.extend(device.map(|d| (number, d)));
                    answer
                }
                None => Answer::WrongState,
            },
            Command::Open { stream, endpoint: number, flow, format, capacity, engine_section, client_section, session, own_session, silent } => {
                let place = Place { session, own_session, silent };
                // both are taken over first, so that they are closed whatever comes next
                let (engine, client) = (own(engine_section), own(client_section));
                if self.open().any(|(_, e)| e.has(stream)) {
                    return Answer::WrongState;
                }
                let meter = self.levels.as_ref().filter(|_| flow == Flow::Playback).and_then(|l| l.line(Owner::Stream(stream, number.get()), format.channels()));
                let Some((_, endpoint)) = self.open().find(|(n, _)| *n == number && flow != Flow::Capture) else { return Answer::DeviceFailed };
                match StreamPort::open(engine, client, format, capacity, endpoint.period_frames(), flow == Flow::Loopback) {
                    Ok(port) if flow == Flow::Loopback => endpoint.record(stream, port, format, capacity, place),
                    Ok(mut port) => {
                        port.set_meter(meter);
                        endpoint.add(stream, port, format, capacity, place)
                    }
                    Err(_) => Answer::NoMemory,
                }
            }
            Command::Start(s) => self.of(s, |e| e.start(s)),
            Command::Stop(s) => self.of(s, |e| e.stop(s)),
            Command::Reset(s) => self.of(s, |e| e.reset(s)),
            Command::SetVolumes(s, volumes) => self.of(s, |e| e.set_volumes(s, volumes)),
            Command::SetEvent(s, event) => {
                let event = Event::from_handle(own(event));
                self.of(s, |e| e.set_event(s, event))
            }
            Command::Close(s) => self.of(s, |e| e.close(s)),
            Command::Levels(table) => {
                let table = own(table);
                if self.levels.is_some() || !self.devices.is_empty() {
                    return Answer::WrongState;
                }
                self.levels = Levels::open(&table).ok().map(Arc::new);
                if self.levels.is_some() { Answer::Done } else { Answer::NoMemory }
            }
        }
    }

    fn take(&mut self, number: EndpointId) -> Option<Device> {
        self.devices.iter().position(|(n, _)| *n == number).map(|at| self.devices.swap_remove(at).1)
    }

    fn open(&mut self) -> impl Iterator<Item = (EndpointId, &mut Endpoint)> {
        self.devices.iter_mut().filter_map(|(n, d)| if let Device::Open(e) = d { Some((*n, e)) } else { None })
    }

    /// Asks the endpoint that this stream plays to.
    fn of(&mut self, stream: StreamId, ask: impl FnOnce(&mut Endpoint) -> Answer) -> Answer {
        self.open().find(|(_, e)| e.has(stream)).map_or(Answer::UnknownStream, |(_, e)| ask(e))
    }
}

/// What has become of the device, and the answer to it. Does not wait.
fn look(device: Device) -> (Option<Device>, Answer) {
    match device {
        Device::Opening(t) if t.is_finished() => match t.join() {
            Ok(Ok(e)) => {
                let work = e.work();
                (Some(Device::Open(e)), Answer::Opened(work))
            }
            Ok(Err(answer)) => (None, answer),
            Err(_) => (None, Answer::DeviceFailed),
        },
        Device::Closing(t) if t.is_finished() => (None, t.join().map_or(Answer::DeviceFailed, Answer::Closed)),
        Device::Open(e) => {
            let work = e.work();
            (Some(Device::Open(e)), Answer::Opened(work))
        }
        waiting => (Some(waiting), Answer::NotYet),
    }
}

fn own(n: HandleNumber) -> Handle {
    // SAFETY: the service has made this handle for this process and for this one request.
    unsafe { Handle::from_number(n) }
}
