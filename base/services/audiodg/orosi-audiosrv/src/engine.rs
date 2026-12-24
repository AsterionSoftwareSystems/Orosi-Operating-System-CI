// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The connection to the engine
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! One thread owns this value. A fault means that the engine is not usable any more: drop the value, which ends the process.

#[cfg(all(windows, not(build_machine)))]
pub use connection::Engine;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Fault {
    /// No answer in time.
    Hangs,
    /// The process has ended, or its pipe is closed.
    Ended,
    /// An answer that does not belong to the request.
    Nonsense,
}

#[cfg(all(windows, not(build_machine)))]
mod connection {
    use super::Fault;
    use crate::times::{REQUEST, SLICE};
    use orosi_audio_proto::message::{parse_answer, Answer, Command, HandleNumber, Request, MESSAGE_BYTES};
    use orosi_audio_win::child::{Child, Rights};
    use orosi_audio_win::handle::{Handle, SystemError};

    pub struct Engine {
        child: Child,
        sequence: u32,
    }

    impl Engine {
        /// Starts `audiodg.exe` from the system directory.
        pub fn start() -> Result<Self, SystemError> {
            Ok(Self { child: Child::start("audiodg.exe", " /run")?, sequence: 0 })
        }

        pub fn child(&self) -> &Child {
            &self.child
        }

        /// Makes a handle for the engine. It has to go into the next request, and the engine closes it.
        pub fn give(&self, h: &Handle, rights: Rights) -> Result<HandleNumber, SystemError> {
            self.child.give(h, rights)
        }

        pub fn ask(&mut self, command: Command) -> Result<Answer, Fault> {
            self.sequence = self.sequence.wrapping_add(1);
            let mut message = Request { sequence: self.sequence, command }.to_bytes();
            let slices = REQUEST / SLICE;
            let mut left = slices;
            if !self.child.send(&message, SLICE, &mut left).map_err(|_| Fault::Ended)? {
                return Err(Fault::Hangs);
            }
            message = [0; MESSAGE_BYTES];
            if !self.child.receive(&mut message, SLICE, &mut left).map_err(|_| Fault::Ended)? {
                return Err(Fault::Hangs);
            }
            parse_answer(&message, self.sequence).map_err(|_| Fault::Nonsense)
        }
    }
}
