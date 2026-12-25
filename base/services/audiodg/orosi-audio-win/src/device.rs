// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Finds the playback device and opens its pin through wdmaud
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Only the service does this, on a thread of its own, because a driver can take as long as it likes.

use crate::ffi;
use crate::handle::{Handle, SystemError};
use crate::pin::{control, Property, GET};
use crate::text::Text;
use core::num::NonZeroU32;
use core::ptr::{null, null_mut};
use orosi_audio_proto::format::{Format, MAX_BYTES};

/// KSCATEGORY_WDMAUD
const WDMAUD: ffi::Guid = ffi::Guid([0x76, 0x7E, 0x22, 0x3E, 0x0D, 0x69, 0xD2, 0x11, 0x81, 0x61, 0, 0, 0xF8, 0x77, 0x5B, 0xF1]);
const WAVE_OUT: u32 = 2;
/// The longest name of a device that is asked for.
pub const UNITS: usize = 520;

const OPEN: u32 = 0;
const COUNT: u32 = 2;
const PATH: u32 = 15;
const CONNECTOR: u32 = 22;
const DUPLICATE_PIN: u32 = 18;
const PREFERRED_FORMAT: u32 = 19;

#[cfg(target_pointer_width = "64")]
const VALUES: usize = 288;
#[cfg(target_pointer_width = "32")]
const VALUES: usize = 280;

/// WDMAUD_DEVICE_INFO. It begins with a KSSTREAM_HEADER, which these requests do not use.
#[repr(C, align(8))]
struct Info {
    header: [u8; 40 + 2 * size_of::<usize>()],
    kind: u32,
    index: usize,
    device: ffi::Raw,
    count: u32,
    flags: u32,
    values: Values,
}

#[repr(C, align(8))]
struct Values([u8; VALUES]);

#[cfg(target_pointer_width = "64")]
const _: () = assert!(size_of::<Info>() == 376 && core::mem::offset_of!(Info, values) == 88);
#[cfg(target_pointer_width = "32")]
const _: () = assert!(size_of::<Info>() == 352 && core::mem::offset_of!(Info, values) == 72);

impl Info {
    fn new(index: usize) -> Self {
        Self { header: [0; 40 + 2 * size_of::<usize>()], kind: WAVE_OUT, index, device: null_mut(), count: 0, flags: 0, values: Values([0; VALUES]) }
    }

    /// For requests that write a text: its address and size. The driver checks both, and writes while the call lasts.
    fn point_to(&mut self, text: &mut [u16; UNITS]) {
        let (address, bytes) = (text.as_mut_ptr() as usize, (UNITS * 2) as u32);
        self.values.0.iter_mut().zip(address.to_ne_bytes().into_iter().chain(bytes.to_ne_bytes())).for_each(|(d, v)| *d = v);
    }
}

/// KSPROPSETID_Pin
const PIN: [u8; 16] = [0x60, 0x49, 0x13, 0x8C, 0xAD, 0x51, 0xCF, 0x11, 0x87, 0x8A, 0x94, 0xF8, 1, 0xC1, 0, 0];
const INSTANCES: u32 = 0;
const PINS: u32 = 1;
const DATA_FLOW: u32 = 2;
const COMMUNICATION: u32 = 7;

/// KSP_PIN
#[repr(C)]
struct AboutPin {
    property: Property,
    pin: u32,
    reserved: u32,
}

/// KSPIN_CINSTANCES
#[repr(C)]
#[derive(Default)]
struct Instances {
    possible: u32,
    current: u32,
}

const _: () = assert!(size_of::<AboutPin>() == 32 && size_of::<Instances>() == 8);

/// An open connection to wdmaud. Pins that were opened through it live on when it is closed, as long as they have a handle.
pub struct Devices(Handle);

impl Devices {
    pub fn open() -> Result<Self, SystemError> {
        const PRESENT: u32 = 0;
        // the list is made of texts that end with zero; the first one is enough
        let mut path = Text::<520>::new("");
        // SAFETY: a GUID, no instance, and a buffer with its length.
        let r = unsafe { ffi::CM_Get_Device_Interface_ListW(&WDMAUD, null(), path.pointer_mut()?, 520, PRESENT) };
        const NO_DEVICE: SystemError = SystemError(20); // ERROR_BAD_UNIT
        if r != 0 {
            return Err(NO_DEVICE);
        }
        // SAFETY: a text that ends with zero; an empty one is refused by the system.
        unsafe { Self::at(path.pointer()?) }
    }

    /// # Safety
    /// `path` is a text that ends with zero.
    pub unsafe fn at(path: *const u16) -> Result<Self, SystemError> {
        // SAFETY: as promised by the caller.
        Handle::new(unsafe {
            ffi::CreateFileW(path, ffi::GENERIC_READ | ffi::GENERIC_WRITE, ffi::FILE_SHARE_READ | ffi::FILE_SHARE_WRITE, null(), ffi::OPEN_EXISTING, 0, null_mut())
        })
        .map(Self)
    }

    /// Number of playback devices.
    pub fn count(&self) -> Result<u32, SystemError> {
        let mut i = Info::new(0);
        self.ask(COUNT, &mut i)?;
        Ok(i.count)
    }

    /// The format that the device plays best. `None` if this service cannot use it.
    pub fn format(&self, index: u32) -> Result<Option<Format>, SystemError> {
        let mut i = Info::new(index as usize);
        self.ask(PREFERRED_FORMAT, &mut i)?;
        Ok(i.values.0.get(..MAX_BYTES).and_then(|b| Format::parse(b).ok()))
    }

    /// A pin of the device that plays this format.
    pub fn pin(&self, index: u32, format: Format) -> Result<Handle, SystemError> {
        let mut i = Info::new(index as usize);
        for (d, v) in i.values.0.iter_mut().zip(format.to_bytes()) {
            *d = v;
        }
        self.ask(OPEN, &mut i)?;
        let mut pin = Info::new(index as usize);
        pin.device = i.device;
        self.ask(DUPLICATE_PIN, &mut pin)?;
        let mut h = [0; size_of::<usize>()];
        h.iter_mut().zip(pin.values.0).for_each(|(d, v)| *d = v);
        Handle::new(usize::from_ne_bytes(h) as ffi::Raw)
    }

    /// Whether the device plays for somebody else and has no pin left. Opening a pin says only that it did not work.
    pub fn is_taken(&self, index: u32) -> Result<bool, SystemError> {
        const IN: u32 = 1;
        const SINK: u32 = 1;
        const MOST_PINS: u32 = 64;
        let filter = self.filter(index)?;
        let mut pins = 0u32;
        control(&filter, None, &Property { set: PIN, id: PINS, flags: GET }, &mut pins)?;
        for pin in 0..pins.min(MOST_PINS) {
            let about = |id| AboutPin { property: Property { set: PIN, id, flags: GET }, pin, reserved: 0 };
            let (mut flow, mut communication, mut i) = (0u32, 0u32, Instances::default());
            control(&filter, None, &about(DATA_FLOW), &mut flow)?;
            control(&filter, None, &about(COMMUNICATION), &mut communication)?;
            if (flow, communication) != (IN, SINK) {
                continue;
            }
            control(&filter, None, &about(INSTANCES), &mut i)?;
            if i.possible != 0 && i.current >= i.possible {
                return Ok(true);
            }
        }
        Ok(false)
    }

    /// What stays the same when wdmaud counts anew: the name of the driver part with the jack, and the pin there. The name
    /// is that of the part with the sound if there is no jack.
    pub fn name(&self, index: u32, name: &mut [u16; UNITS]) -> Result<u32, SystemError> {
        const NOT_FOUND: SystemError = SystemError(1168);
        const NO_PIN: u32 = u32::MAX;
        let mut i = Info::new(index as usize);
        i.point_to(name);
        match self.ask(CONNECTOR, &mut i) {
            Ok(()) => {
                const AT: usize = size_of::<usize>() + 4;
                let pin = i.values.0.get(AT..AT + 4).and_then(|b| b.try_into().ok()).map_or(NO_PIN, u32::from_ne_bytes);
                Ok(pin)
            }
            Err(NOT_FOUND) => {
                let mut i = Info::new(index as usize);
                i.point_to(name);
                self.ask(PATH, &mut i).map(|()| NO_PIN)
            }
            Err(e) => Err(e),
        }
    }

    /// The part of the driver that has the pins for sound.
    fn filter(&self, index: u32) -> Result<Handle, SystemError> {
        const PREFIX: usize = 4;
        const INVALID_DATA: SystemError = SystemError(13);
        let mut path = [0u16; UNITS];
        let mut i = Info::new(index as usize);
        i.point_to(&mut path);
        self.ask(PATH, &mut i)?;
        // the driver says it with the prefix of the kernel
        let mut name = Text::<UNITS>::new("\\\\?\\");
        path.get(PREFIX..).unwrap_or_default().iter().take_while(|u| **u != 0).for_each(|u| name.push(*u));
        if name.units().len() <= PREFIX {
            return Err(INVALID_DATA);
        }
        // SAFETY: a text that ends with zero.
        Handle::new(unsafe {
            ffi::CreateFileW(name.pointer()?, ffi::GENERIC_READ | ffi::GENERIC_WRITE, ffi::FILE_SHARE_READ | ffi::FILE_SHARE_WRITE, null(), ffi::OPEN_EXISTING, 0, null_mut())
        })
    }

    fn ask(&self, request: u32, info: &mut Info) -> Result<(), SystemError> {
        // CTL_CODE(FILE_DEVICE_SOUND, request, METHOD_BUFFERED, FILE_CREATE_TREE_CONNECTION | FILE_ANY_ACCESS)
        let code = 0x3D_0000 | request << 2;
        let (mut got, bytes) = (0, size_of::<Info>() as u32);
        let info: *mut Info = info;
        // SAFETY: the same structure is read and written, and the call returns when the driver is done with it.
        if unsafe { ffi::DeviceIoControl(self.0.raw(), code, info.cast(), bytes, info.cast(), bytes, &mut got, null_mut()) } == 0 { Err(SystemError::last()) } else { Ok(()) }
    }
}

/// Makes a second handle to the pin inside another process, which then owns it.
pub fn give_pin(process: &Handle, pin: &Handle) -> Result<NonZeroU32, SystemError> {
    const INVALID_DATA: u32 = 13;
    let mut there = null_mut();
    // SAFETY: open handles, and `there` lives here.
    if unsafe { ffi::DuplicateHandle(ffi::GetCurrentProcess(), pin.raw(), process.raw(), &mut there, 0, 0, ffi::DUPLICATE_SAME_ACCESS) } == 0 {
        return Err(SystemError::last());
    }
    NonZeroU32::new(there as usize as u32).ok_or(SystemError(INVALID_DATA))
}

/// Closes the handle in the other process. Only for one that the process has not been told about.
pub fn take_back(process: &Handle, number: NonZeroU32) {
    let h = number.get() as i32 as isize as ffi::Raw;
    // SAFETY: an open process and the number of a handle in it; without a target the handle is only closed.
    unsafe { ffi::DuplicateHandle(process.raw(), h, null_mut(), null_mut(), 0, 0, ffi::DUPLICATE_CLOSE_SOURCE) };
}

/// Hears what happens to a device. The calls come on a thread of the system.
pub trait Holder: Sync {
    /// Windows wants to take the device away. It asks the drivers when this returns.
    fn leaves(&self);
    /// It was not taken away.
    fn stays(&self);
    fn gone(&self);
    fn arrives(&self);
}

/// Dropping it waits for a call that is going on.
pub struct Watch(ffi::Raw);

// SAFETY: the system allows every thread to end it.
unsafe impl Send for Watch {}

impl Devices {
    /// Watches a playback device for `holder`.
    pub fn watch<H: Holder>(&self, index: u32, holder: &'static H) -> Result<Watch, SystemError> {
        const HANDLE: u32 = 1;
        // the system remembers the device, not the handle
        let filter = self.filter(index)?;
        let f = ffi::NotifyFilter { bytes: size_of::<ffi::NotifyFilter>() as u32, flags: 0, kind: HANDLE, reserved: 0, target: [filter.raw() as usize, 0], rest: REST };
        register(&f, holder)
    }
}

/// `arrives` is called when a playback device is added.
pub fn watch_arrivals<H: Holder>(holder: &'static H) -> Result<Watch, SystemError> {
    /// KSCATEGORY_RENDER
    const RENDER: [u8; 16] = [0x3E, 0x77, 0xE8, 0x65, 0x56, 0x8F, 0xD0, 0x11, 0xA3, 0xB9, 0, 0xA0, 0xC9, 0x22, 0x31, 0x96];
    const INTERFACE: u32 = 0;
    let mut f = ffi::NotifyFilter { bytes: size_of::<ffi::NotifyFilter>() as u32, flags: 0, kind: INTERFACE, reserved: 0, target: [0; 2], rest: REST };
    let (_, class, _) = {
        // SAFETY: plain numbers, seen as bytes.
        unsafe { f.target.align_to_mut::<u8>() }
    };
    class.iter_mut().chain(f.rest.iter_mut()).zip(RENDER).for_each(|(d, v)| *d = v);
    register(&f, holder)
}

const REST: [u8; 400 - 2 * size_of::<usize>()] = [0; 400 - 2 * size_of::<usize>()];

fn register<H: Holder>(f: &ffi::NotifyFilter, holder: &'static H) -> Result<Watch, SystemError> {
    let mut n = null_mut();
    // SAFETY: a whole filter, and a holder that lives for ever.
    let r = unsafe { ffi::CM_Register_Notification(f, (holder as *const H).cast(), heard::<H>, &mut n) };
    if r == 0 { Ok(Watch(n)) } else { Err(SystemError(r)) }
}

impl Drop for Watch {
    fn drop(&mut self) {
        // SAFETY: made by the system, and only ended here.
        unsafe { ffi::CM_Unregister_Notification(self.0) };
    }
}

extern "system" fn heard<H: Holder>(_: ffi::Raw, holder: *const core::ffi::c_void, action: u32, _: *const core::ffi::c_void, _: u32) -> u32 {
    const ARRIVAL: u32 = 0;
    const QUERY_REMOVE: u32 = 2;
    const QUERY_REMOVE_FAILED: u32 = 3;
    // after a question that was agreed to
    const REMOVE_PENDING: u32 = 4;
    // without a question
    const REMOVE_COMPLETE: u32 = 5;
    // SAFETY: the holder of `watch`.
    let holder = unsafe { &*holder.cast::<H>() };
    match action {
        ARRIVAL => holder.arrives(),
        QUERY_REMOVE => holder.leaves(),
        QUERY_REMOVE_FAILED => holder.stays(),
        REMOVE_PENDING | REMOVE_COMPLETE => holder.gone(),
        _ => {}
    }
    0
}
