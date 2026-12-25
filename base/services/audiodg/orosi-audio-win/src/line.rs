// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Hands packets of sound to the pin of a playback device
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Kernel streaming, IOCTL_KS_WRITE_STREAM: the driver owns header, samples and OVERLAPPED of a packet until the request
//! has ended. They live in memory of their own that is freed only after that.

use crate::ffi;
use crate::handle::{Event, Handle, SystemError};
use crate::pin::{set_state, ACQUIRE, PAUSE, RUN, STOP};
use crate::wait::wait;
use alloc::vec::Vec;
use core::ffi::c_void;
use core::ptr::null_mut;
use orosi_audio_engine::output::{Failed, MOST_BYTES};
use orosi_audio_engine::packets::{Line, PACKETS};

/// KSSTREAM_HEADER
#[repr(C)]
struct Header {
    size: u32,
    flags: u32,
    time: i64,
    numerator: u32,
    denominator: u32,
    duration: i64,
    extent: u32,
    used: u32,
    data: *mut c_void,
    options: u32,
    #[cfg(target_pointer_width = "64")]
    reserved: u32,
}

#[cfg(target_pointer_width = "64")]
const _: () = assert!(size_of::<Header>() == 56 && core::mem::offset_of!(Header, data) == 40);
#[cfg(target_pointer_width = "32")]
const _: () = assert!(size_of::<Header>() == 48 && core::mem::offset_of!(Header, data) == 40);

struct Packet {
    request: ffi::Overlapped,
    header: Header,
    /// The driver may still use this packet.
    away: bool,
}

pub struct PinLine {
    handle: Handle,
    done: Event,
    signal: Event,
    /// `PACKETS` places that never move, reached through the pointer only
    packets: *mut Packet,
    samples: *mut u8,
    bytes: usize,
    _memory: (Vec<Packet>, Vec<u32>),
}

// SAFETY: the memory belongs to this value, and only the thread that has it uses the pointers.
unsafe impl Send for PinLine {}

impl PinLine {
    /// Takes over an open pin. `done` serves its other requests.
    pub fn new(handle: Handle, done: Event, frame: u32, period: u32) -> Result<Self, SystemError> {
        const NO_MEMORY: SystemError = SystemError(8);
        const INVALID_PARAMETER: SystemError = SystemError(87);
        let bytes = period.checked_mul(frame).filter(|b| (1..=MOST_BYTES / PACKETS as u32).contains(b)).ok_or(INVALID_PARAMETER)?;
        let signal = Event::new()?;
        // each packet begins at a word
        let words = bytes.div_ceil(4) as usize;
        let (mut packets, mut samples) = (Vec::new(), Vec::new());
        packets.try_reserve_exact(PACKETS).map_err(|_| NO_MEMORY)?;
        samples.try_reserve_exact(words * PACKETS).map_err(|_| NO_MEMORY)?;
        samples.resize(words * PACKETS, 0u32);
        let base = samples.as_mut_ptr();
        for i in 0..PACKETS {
            let header = Header {
                size: size_of::<Header>() as u32,
                flags: 0,
                time: 0,
                numerator: 1,
                denominator: 1,
                duration: 0,
                extent: bytes,
                used: bytes,
                // SAFETY: inside the memory that was just made.
                data: unsafe { base.add(i * words) }.cast(),
                options: 0,
                #[cfg(target_pointer_width = "64")]
                reserved: 0,
            };
            packets.push(Packet { request: ffi::Overlapped { internal: 0, internal_high: 0, offset: 0, offset_high: 0, event: null_mut() }, header, away: false });
        }
        Ok(Self { handle, done, signal, packets: packets.as_mut_ptr(), samples: base.cast(), bytes: bytes as usize, _memory: (packets, samples) })
    }

    /// Set when a packet came back.
    pub fn signal(&self) -> &Event {
        &self.signal
    }

    fn packet(&self, i: usize) -> Result<*mut Packet, Failed> {
        // SAFETY: inside the memory.
        if i < PACKETS { Ok(unsafe { self.packets.add(i) }) } else { Err(Failed) }
    }

    /// `None` while the driver has it, then whether it was played.
    fn result(&self, p: *mut Packet) -> Option<bool> {
        let mut n = 0;
        // SAFETY: a packet of this pin whose request was made. The call only reads the state of the request.
        let ok = unsafe { ffi::GetOverlappedResult(self.handle.raw(), (&raw const (*p).request).cast(), &mut n, 0) } != 0;
        if !ok && SystemError::last() == SystemError(ffi::ERROR_IO_INCOMPLETE) { None } else { Some(ok) }
    }
}

impl Line for PinLine {
    fn prepare(&mut self) -> Result<(), Failed> {
        set_state(&self.handle, &self.done, ACQUIRE)?;
        set_state(&self.handle, &self.done, PAUSE)
    }

    fn play(&mut self) -> Result<(), Failed> {
        set_state(&self.handle, &self.done, RUN)
    }

    fn stop(&mut self) -> Result<(), Failed> {
        // all three, also if one is refused
        let r = [PAUSE, ACQUIRE, STOP].map(|s| set_state(&self.handle, &self.done, s));
        for i in 0..PACKETS {
            let p = self.packet(i)?;
            // SAFETY: inside the memory; the driver does not use this field.
            if !unsafe { (*p).away } {
                continue;
            }
            // most drivers have given it back when they stopped
            if self.result(p).is_none() {
                // SAFETY: a request of this process that has not ended.
                unsafe { ffi::CancelIoEx(self.handle.raw(), (&raw const (*p).request).cast()) };
                // All packets share the signal, so each one is asked again. A driver that never ends a request is noticed
                // by the service, and freeing the memory would be worse.
                while self.result(p).is_none() {
                    wait(&self.signal, 10);
                }
            }
            // SAFETY: as above.
            unsafe { (*p).away = false };
        }
        r.into_iter().collect()
    }

    fn send(&mut self, packet: usize, samples: &[u8]) -> Result<(), Failed> {
        // CTL_CODE(FILE_DEVICE_KS, 4, METHOD_NEITHER, FILE_WRITE_ACCESS)
        const WRITE_STREAM: u32 = 0x2F_8013;
        let p = self.packet(packet)?;
        // SAFETY: inside the memory; the driver does not use this field.
        if samples.len() != self.bytes || unsafe { (*p).away } {
            return Err(Failed);
        }
        let mut n = 0;
        // SAFETY: the driver does not have this packet, so nothing else uses it. Samples and packet stay where they are until
        // the request has ended.
        let ok = unsafe {
            core::ptr::copy_nonoverlapping(samples.as_ptr(), self.samples.add(packet * self.bytes.div_ceil(4) * 4), self.bytes);
            (*p).request = ffi::Overlapped { internal: 0, internal_high: 0, offset: 0, offset_high: 0, event: self.signal.handle().raw() };
            (*p).header.used = self.bytes as u32;
            (*p).header.options = 0;
            let header = (&raw mut (*p).header).cast();
            ffi::DeviceIoControl(self.handle.raw(), WRITE_STREAM, null_mut(), 0, header, size_of::<Header>() as u32, &mut n, (&raw mut (*p).request).cast())
        } != 0;
        if !ok && SystemError::last() != SystemError(ffi::ERROR_IO_PENDING) {
            return Err(Failed);
        }
        // SAFETY: as above.
        unsafe { (*p).away = true };
        Ok(())
    }

    fn is_back(&mut self, packet: usize) -> Result<bool, Failed> {
        let p = self.packet(packet)?;
        // SAFETY: inside the memory; the driver does not use this field.
        if !unsafe { (*p).away } {
            return Ok(true);
        }
        match self.result(p) {
            None => Ok(false),
            Some(ok) => {
                // SAFETY: as above.
                unsafe { (*p).away = false };
                if ok { Ok(true) } else { Err(Failed) }
            }
        }
    }

    fn wake(&mut self) {
        self.signal.set();
    }
}

impl Drop for PinLine {
    fn drop(&mut self) {
        // the device may be gone already; what counts is that no packet is away afterwards
        let _ = self.stop();
    }
}
