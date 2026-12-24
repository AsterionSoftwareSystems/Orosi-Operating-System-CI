// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The thread that talks to the audio devices
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Opening a device calls its driver, and a driver may need long or never come back. So only this thread does it, and it
//! alone closes handles of devices. The hub waits a limited time and goes on without a device if need be.

use crate::desk::Desk;
use crate::hub::{Device, NoPin, Note};
use crate::leave::Leave;
use crate::times::SLICE;
use core::num::NonZeroU32;
use orosi_audio_proto::message::HandleNumber;
use orosi_audio_win::device::{give_pin, take_back, Devices, Holder, Watch};
use orosi_audio_win::events::report_error;
use orosi_audio_win::handle::{Event, Handle, SystemError};
use orosi_audio_win::lock::Lock;
use orosi_audio_win::wait::{milliseconds, wait};

/// Slices that the hub waits for a pin.
const PATIENCE: u32 = 10;
/// Slices that Windows waits for the hub when it takes a device away.
const FAREWELL: u32 = 30;
/// While there is no device, one is looked for this often.
const LOOK: u32 = 2_000;
/// The only device that is used until there is a list for programs to choose from.
const FIRST: u32 = 0;

/// The process that gets the pin, and the format.
struct Order {
    engine: Handle,
    device: Device,
}

/// The handle is there in the engine. The process belongs to it, so that the handle can be taken back.
struct Placed {
    engine: Handle,
    number: Result<HandleNumber, NoPin>,
}

/// Entries that wait for the event log.
#[derive(Clone, Copy, Default)]
struct Notes {
    engine: bool,
    device: bool,
}

pub struct Endpoints {
    notes: Lock<Notes>,
    device: Lock<Option<Device>>,
    leave: Lock<Leave>,
    left: Event,
    desk: Lock<Desk<Order, Placed>>,
    asked: Event,
    done: Event,
    stopping: Lock<bool>,
}

impl Endpoints {
    pub fn new() -> Result<Self, SystemError> {
        Ok(Self { notes: Lock::new(Notes::default()), device: Lock::new(None), leave: Lock::new(Leave::Stays), left: Event::new()?, desk: Lock::new(Desk::Free), asked: Event::new()?, done: Event::new()?, stopping: Lock::new(false) })
    }

    /// What the last look has shown. Nothing while Windows takes the device away.
    pub fn device(&self) -> Option<Device> {
        let open = self.leave.lock().is_open(milliseconds());
        if open { *self.device.lock() } else { None }
    }

    /// For the hub: whether it has to close the device.
    pub fn is_due(&self) -> bool {
        self.leave.lock().is_due()
    }

    /// For the hub: the engine has closed the device.
    pub fn closed(&self, now: u64) {
        let mut leave = self.leave.lock();
        *leave = leave.closed(now);
        drop(leave);
        self.left.set();
    }

    /// For the hub: puts a pin of the device into the engine.
    pub fn pin(&self, engine: &Handle, device: &Device) -> Result<HandleNumber, NoPin> {
        let order = Order { engine: engine.duplicate().map_err(|_| NoPin::Failed)?, device: *device };
        if !self.desk.lock().ask(order) {
            return Err(NoPin::Failed);
        }
        self.asked.set();
        for _ in 0..PATIENCE {
            wait(&self.done, SLICE);
            // an old signal does no harm
            let placed = self.desk.lock().collect();
            if let Some(p) = placed {
                return p.number;
            }
        }
        let placed = self.desk.lock().give_up();
        placed.map_or(Err(NoPin::Failed), |p| p.number)
    }

    /// For the hub: this thread writes it into the event log.
    pub fn note(&self, what: Note) {
        let mut notes = self.notes.lock();
        match what {
            Note::EngineFailed => notes.engine = true,
            Note::DeviceFailed => notes.device = true,
        }
        drop(notes);
        self.asked.set();
    }

    fn write_notes(&self) {
        let notes = core::mem::take(&mut *self.notes.lock());
        if notes.engine {
            report_error("AudioSrv", 1, "The audio engine did not start, ended unexpectedly or did not answer. Programs that were playing have lost their sound. It starts again when a program plays.");
        }
        if notes.device {
            report_error("AudioSrv", 2, "The playback device could not be opened or failed while it was playing. It is tried again when a program plays.");
        }
    }

    pub fn stop(&self) {
        *self.stopping.lock() = true;
        self.asked.set();
    }

    /// The thread itself.
    pub fn run(&'static self) {
        let mut watch = None;
        loop {
            if *self.stopping.lock() {
                return;
            }
            let order = self.desk.lock().take();
            if let Some(o) = order {
                self.carry_out(o, &mut watch);
                continue;
            }
            self.write_notes();
            let known = self.device.lock().is_some();
            if !known {
                self.look(&mut watch);
            }
            wait(&self.asked, if known { u32::MAX } else { LOOK });
        }
    }

    /// Looks for the device and watches it.
    fn look(&'static self, watch: &mut Option<Watch>) {
        // this waits for a call that is going on, so no lock is held
        *watch = None;
        let found = look();
        *watch = found.and_then(|_| Devices::open().ok()?.watch(FIRST, self).ok());
        *self.device.lock() = found;
    }

    fn carry_out(&'static self, o: Order, watch: &mut Option<Watch>) {
        let number = place(&o);
        if number == Err(NoPin::Failed) {
            // it may have gone, or another one may have taken its place
            self.look(watch);
        }
        let late = self.desk.lock().finish(Placed { engine: o.engine, number });
        self.done.set();
        if let Some(Placed { engine, number: Ok(n) }) = late {
            take_back(&engine, n);
        }
    }
}

impl Holder for Endpoints {
    fn leaves(&self) {
        *self.leave.lock() = Leave::Asked;
        for _ in 0..FAREWELL {
            let due = self.is_due();
            if !due {
                return;
            }
            wait(&self.left, SLICE);
        }
        // if it is still open, the drivers refuse
    }

    fn stays(&self) {
        *self.leave.lock() = Leave::Stays;
    }

    fn gone(&self) {
        *self.leave.lock() = Leave::Gone;
        *self.device.lock() = None;
        self.asked.set();
    }
}

fn place(o: &Order) -> Result<HandleNumber, NoPin> {
    let devices = Devices::open().map_err(|_| NoPin::Failed)?;
    match devices.pin(FIRST, o.device.format) {
        Ok(pin) => give_pin(&o.engine, &pin).map_err(|_| NoPin::Failed),
        Err(_) if devices.is_taken(FIRST) == Ok(true) => Err(NoPin::Taken),
        Err(_) => Err(NoPin::Failed),
    }
}

fn look() -> Option<Device> {
    let devices = Devices::open().ok()?;
    if devices.count().ok()? == 0 {
        return None;
    }
    let format = devices.format(FIRST).ok()??;
    // ten milliseconds
    Some(Device { format, period: NonZeroU32::new(format.rate() / 100)? })
}
