// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The pin of a playback device with a buffer that program and device share
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Kernel streaming, WaveRT: the driver maps its buffer into this process, sets an event each time a period has been
//! played, and tells the position. What the driver says is checked before it is used. A driver without such a buffer takes
//! packets instead.

use crate::ffi;
use crate::handle::{Event, Handle, SystemError};
#[cfg(feature = "heap")]
use crate::line::PinLine;
use core::ffi::c_void;
use core::ptr::{null_mut, NonNull};
use core::sync::atomic::{AtomicU32, AtomicU8, Ordering};
use orosi_audio_engine::output::{buffer_is_usable, words, Device, Failed, Position, MOST_BYTES};
#[cfg(feature = "heap")]
use orosi_audio_engine::packets::Packets;

type Guid = [u8; 16];
const REAL_TIME: Guid = [0x8C, 0xA4, 0x55, 0xA8, 0x78, 0x2F, 0x29, 0x47, 0x90, 0x51, 0x19, 0x68, 0x74, 0x6B, 0x9E, 0xEF];
const AUDIO: Guid = [0xA0, 0xAA, 0xFF, 0x45, 0x1B, 0x6E, 0xD0, 0x11, 0xBC, 0xF2, 0x44, 0x45, 0x53, 0x54, 0, 0];
const CONNECTION: Guid = [0x20, 0xC9, 0x58, 0x1D, 0x9B, 0xAC, 0xCF, 0x11, 0xA5, 0xD6, 0x28, 0xDB, 4, 0xC1, 0, 0];

const BUFFER_WITH_NOTIFICATION: u32 = 5;
const REGISTER_EVENT: u32 = 6;
const AUDIO_POSITION: u32 = 5;
const STATE: u32 = 0;
pub(crate) const GET: u32 = 1;
const SET: u32 = 2;

pub(crate) const STOP: u32 = 0;
pub(crate) const ACQUIRE: u32 = 1;
pub(crate) const PAUSE: u32 = 2;
pub(crate) const RUN: u32 = 3;

#[repr(C)]
pub(crate) struct Property {
    pub set: Guid,
    pub id: u32,
    pub flags: u32,
}

#[repr(C)]
struct BufferRequest {
    property: Property,
    address: *mut c_void,
    bytes: u32,
    signals: u32,
}

#[repr(C)]
struct Buffer {
    address: *mut c_void,
    bytes: u32,
    barrier: i32,
}

#[repr(C)]
struct EventRequest {
    property: Property,
    event: ffi::Raw,
}

#[repr(C)]
#[derive(Default)]
struct Offsets {
    play: u64,
    read: u64,
}

#[cfg(target_pointer_width = "64")]
const _: () = assert!(size_of::<BufferRequest>() == 40 && size_of::<Buffer>() == 16 && size_of::<EventRequest>() == 32);
#[cfg(target_pointer_width = "32")]
const _: () = assert!(size_of::<BufferRequest>() == 36 && size_of::<Buffer>() == 12 && size_of::<EventRequest>() == 28);

/// Any open pin, whichever way it takes the sound.
#[cfg(feature = "heap")]
pub enum Pin {
    Buffer(BufferPin),
    Packets(Packets<PinLine>),
}

#[cfg(feature = "heap")]
impl Pin {
    /// Takes over an open pin. `frame` is the size of a frame of the pin's format.
    pub fn new(handle: Handle, frame: u32, period: u32) -> Result<Self, SystemError> {
        let done = Event::new()?;
        match BufferPin::ask(&handle, &done, frame, period) {
            Ok((base, bytes)) => BufferPin::new(handle, done, base, bytes, frame).map(Self::Buffer),
            // invalid function, not supported, not found, set not found: the driver does not know such buffers
            Err(SystemError(1 | 50 | 1168 | 1170)) => PinLine::new(handle, done, frame, period).map(|l| Self::Packets(Packets::new(l, frame, period))),
            Err(e) => Err(e),
        }
    }

    /// Set by the driver when it has played a period.
    pub fn signal(&self) -> &Event {
        match self {
            Self::Buffer(p) => &p.signal,
            Self::Packets(p) => p.line().signal(),
        }
    }

    fn device(&mut self) -> &mut dyn Device {
        match self {
            Self::Buffer(p) => p,
            Self::Packets(p) => p,
        }
    }
}

#[cfg(feature = "heap")]
impl Device for Pin {
    fn frames(&self) -> u32 {
        match self {
            Self::Buffer(p) => p.frames(),
            Self::Packets(p) => p.frames(),
        }
    }

    fn prepare(&mut self) -> Result<(), Failed> {
        self.device().prepare()
    }

    fn play(&mut self) -> Result<(), Failed> {
        self.device().play()
    }

    fn stop(&mut self) -> Result<(), Failed> {
        self.device().stop()
    }

    fn position(&mut self) -> Result<Position, Failed> {
        self.device().position()
    }

    fn write(&mut self, frame: u32, samples: &[u8]) {
        self.device().write(frame, samples);
    }
}

pub struct BufferPin {
    handle: Handle,
    done: Event,
    signal: Event,
    base: NonNull<u8>,
    bytes: u32,
    frame: u32,
}

// SAFETY: the buffer stays mapped as long as the pin is open, and every access to it is atomic.
unsafe impl Send for BufferPin {}

impl BufferPin {
    /// Asks for a buffer of two periods.
    fn ask(handle: &Handle, done: &Event, frame: u32, period: u32) -> Result<(NonNull<u8>, u32), SystemError> {
        const INVALID_PARAMETER: u32 = 87;
        const INVALID_DATA: u32 = 13;
        let wanted = period.checked_mul(frame).and_then(|b| b.checked_mul(2)).filter(|b| (1..=MOST_BYTES).contains(b)).ok_or(SystemError(INVALID_PARAMETER))?;
        let request = BufferRequest { property: Property { set: REAL_TIME, id: BUFFER_WITH_NOTIFICATION, flags: GET }, address: null_mut(), bytes: wanted, signals: 2 };
        let mut buffer = Buffer { address: null_mut(), bytes: 0, barrier: 0 };
        control(handle, Some(done), &request, &mut buffer)?;
        let base = NonNull::new(buffer.address.cast::<u8>()).ok_or(SystemError(INVALID_DATA))?;
        if !buffer_is_usable(base.as_ptr() as usize, buffer.bytes, frame, period) {
            return Err(SystemError(INVALID_DATA));
        }
        Ok((base, buffer.bytes))
    }

    fn new(handle: Handle, done: Event, base: NonNull<u8>, bytes: u32, frame: u32) -> Result<Self, SystemError> {
        let pin = Self { handle, done, signal: Event::new()?, base, bytes, frame };
        let request = EventRequest { property: Property { set: REAL_TIME, id: REGISTER_EVENT, flags: GET }, event: pin.signal.handle().raw() };
        control(&pin.handle, Some(&pin.done), &request, &mut ())?;
        Ok(pin)
    }

    fn state(&self, state: u32) -> Result<(), Failed> {
        set_state(&self.handle, &self.done, state)
    }

    fn put(&self, at: usize, samples: &[u8]) {
        if at.checked_add(samples.len()).is_none_or(|end| end > self.bytes as usize) {
            return;
        }
        let (first, middle, last) = words(at, samples);
        let bytes = |at: usize, samples: &[u8]| {
            for (i, b) in samples.iter().enumerate() {
                // SAFETY: inside the buffer, checked above. The device reads it at any time.
                unsafe { &*self.base.as_ptr().add(at + i).cast::<AtomicU8>() }.store(*b, Ordering::Relaxed);
            }
        };
        bytes(at, first);
        let at = at + first.len();
        for (i, w) in middle.chunks_exact(4).enumerate() {
            let Ok(w) = <[u8; 4]>::try_from(w) else { return };
            // SAFETY: as above. The buffer begins at a word, checked in `new`, and `words` splits at the words.
            unsafe { &*self.base.as_ptr().add(at + i * 4).cast::<AtomicU32>() }.store(u32::from_ne_bytes(w), Ordering::Relaxed);
        }
        bytes(at + middle.len(), last);
    }
}

impl Device for BufferPin {
    fn frames(&self) -> u32 {
        self.bytes / self.frame
    }

    fn prepare(&mut self) -> Result<(), Failed> {
        for at in (0..self.bytes as usize).step_by(4) {
            self.put(at, &[0; 4]);
        }
        self.state(ACQUIRE)?;
        self.state(PAUSE)
    }

    fn play(&mut self) -> Result<(), Failed> {
        core::sync::atomic::fence(Ordering::SeqCst);
        self.state(RUN)
    }

    fn stop(&mut self) -> Result<(), Failed> {
        // all three, also if one is refused
        let r = [PAUSE, ACQUIRE, STOP].map(|s| self.state(s));
        r.into_iter().collect()
    }

    fn position(&mut self) -> Result<Position, Failed> {
        let mut o = Offsets::default();
        let got = control(&self.handle, Some(&self.done), &Property { set: AUDIO, id: AUDIO_POSITION, flags: GET }, &mut o).map_err(|_| Failed)?;
        let inside = |v: u64| u32::try_from(v).ok().filter(|v| *v <= self.bytes).map(|v| v % self.bytes / self.frame);
        match (inside(o.play), inside(o.read)) {
            (Some(play), Some(read)) if got as usize == size_of::<Offsets>() => Ok(Position { play, read, total: None }),
            _ => Err(Failed),
        }
    }

    fn write(&mut self, frame: u32, samples: &[u8]) {
        if let Some(at) = frame.checked_mul(self.frame) {
            self.put(at as usize, samples);
        }
    }
}

impl Drop for BufferPin {
    fn drop(&mut self) {
        // the device may be gone already
        let _ = self.stop();
    }
}

pub(crate) fn set_state(pin: &Handle, done: &Event, state: u32) -> Result<(), Failed> {
    let mut state = state;
    control(pin, Some(done), &Property { set: CONNECTION, id: STATE, flags: SET }, &mut state).map(|_| ()).map_err(|_| Failed)
}

/// One request to a pin or a filter. It waits for the driver, so the buffers stay valid as long as the driver can use them.
/// `done` is needed if the handle was opened for requests that go on by themselves.
pub(crate) fn control<I, O>(pin: &Handle, done: Option<&Event>, input: &I, output: &mut O) -> Result<u32, SystemError> {
    const IOCTL_KS_PROPERTY: u32 = 0x2F_0003;
    let mut o = ffi::Overlapped { internal: 0, internal_high: 0, offset: 0, offset_high: 0, event: done.map_or(null_mut(), |d| d.handle().raw()) };
    let o: *mut ffi::Overlapped = if done.is_some() { &mut o } else { null_mut() };
    let mut got = 0;
    let out = if size_of::<O>() == 0 { null_mut() } else { (output as *mut O).cast::<c_void>() };
    // SAFETY: both structures are plain data of this size and live until the request has ended.
    let ok = unsafe {
        ffi::DeviceIoControl(pin.raw(), IOCTL_KS_PROPERTY, (input as *const I).cast(), size_of::<I>() as u32, out, size_of::<O>() as u32, &mut got, o.cast()) != 0
    };
    if !ok {
        let e = SystemError::last();
        // SAFETY: the same request; the call returns when it has ended.
        if e != SystemError(ffi::ERROR_IO_PENDING) || unsafe { ffi::GetOverlappedResult(pin.raw(), o.cast_const().cast(), &mut got, 1) } == 0 {
            return Err(if e == SystemError(ffi::ERROR_IO_PENDING) { SystemError::last() } else { e });
        }
    }
    Ok(got)
}
