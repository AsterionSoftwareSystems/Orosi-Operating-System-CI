// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Requests of the audio service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! One request at a time, and every request gets its answer. The thread that mixes never sees the pipe.

use crate::endpoint::Endpoint;
use orosi_audio_proto::message::{answer_bytes, Answer, Command, Flow, HandleNumber, Request, MESSAGE_BYTES};
use orosi_audio_win::handle::{Event, Handle};
use orosi_audio_win::pipe::{Pipe, Standard};
use orosi_audio_win::port::StreamPort;

/// Works until the service closes the pipe. An error means that the engine cannot go on.
pub fn serve() -> Result<(), String> {
    let requests = Pipe::standard(Standard::Input).map_err(|e| format!("no pipe for requests, error {}", e.0))?;
    let answers = Pipe::standard(Standard::Output).map_err(|e| format!("no pipe for answers, error {}", e.0))?;
    let mut endpoint = Endpoint::open()?;
    let mut message = [0; MESSAGE_BYTES];
    while requests.read(&mut message).map_err(|e| format!("reading a request failed, error {}", e.0))? {
        let r = Request::parse(&message).map_err(|e| format!("the service sent a request that is not valid ({e:?})"))?;
        let answer = carry_out(&mut endpoint, r.command);
        answers.write(&answer_bytes(r.sequence, answer)).map_err(|e| format!("sending an answer failed, error {}", e.0))?;
    }
    Ok(())
}

fn carry_out(endpoint: &mut Endpoint, command: Command) -> Answer {
    match command {
        Command::Open { stream, endpoint: number, flow, format, capacity, engine_section, client_section } => {
            // both are taken over first, so that they are closed whatever comes next
            let (engine, client) = (own(engine_section), own(client_section));
            if number != endpoint.number() || flow != Flow::Playback {
                return Answer::DeviceFailed;
            }
            match StreamPort::open(engine, client, format, capacity, endpoint.period_frames()) {
                Ok(port) => endpoint.add(stream, port, format, capacity),
                Err(_) => Answer::NoMemory,
            }
        }
        Command::Start(s) => endpoint.start(s),
        Command::Stop(s) => endpoint.stop(s),
        Command::Reset(s) => endpoint.reset(s),
        Command::SetGain(s, gain) => endpoint.set_gain(s, gain),
        Command::SetEvent(s, event) => endpoint.set_event(s, Event::from_handle(own(event))),
        Command::Close(s) => endpoint.close(s),
    }
}

fn own(n: HandleNumber) -> Handle {
    // SAFETY: the service has made this handle for this process and for this one request.
    unsafe { Handle::from_number(n) }
}
