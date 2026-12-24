// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Finds the playback device and opens its pin through wdmaud
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Only the service does this, on a thread of its own, because a driver can take as long as it likes.

use crate::ffi;
use crate::handle::{Handle, SystemError};
use crate::text::Text;
use core::num::NonZeroU32;
use core::ptr::{null, null_mut};
use orosi_audio_proto::format::{Format, MAX_BYTES};

/// KSCATEGORY_WDMAUD
const WDMAUD: ffi::Guid = ffi::Guid([0x76, 0x7E, 0x22, 0x3E, 0x0D, 0x69, 0xD2, 0x11, 0x81, 0x61, 0, 0, 0xF8, 0x77, 0x5B, 0xF1]);
const WAVE_OUT: u32 = 2;

const OPEN: u32 = 0;
const COUNT: u32 = 2;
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
}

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
        Handle::new(unsafe {
            ffi::CreateFileW(path.pointer()?, ffi::GENERIC_READ | ffi::GENERIC_WRITE, ffi::FILE_SHARE_READ | ffi::FILE_SHARE_WRITE, null(), ffi::OPEN_EXISTING, 0, null_mut())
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
