// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     What a program does for its sessions outside the audio service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::ffi::{self, Raw};
use crate::text::Text;
use core::ptr::{null, null_mut};

/// Longest id of a device, with its zero.
pub const DEVICE: usize = 64;
/// Longest name of a saved volume, with its zero.
pub const NAME: usize = 2 * 260 + 48;

const KEY: &str = "Software\\ReactOS\\Audio\\SessionVolumes";
const CURRENT_USER: Raw = 0x8000_0001_u32 as i32 as isize as Raw;
const BINARY: u32 = 3;
const TOO_LONG: i32 = 0x8007_00CE_u32 as i32;

/// The id of a device.
///
/// # Safety
/// `device` is an `IMMDevice`.
pub unsafe fn device_id(device: *mut core::ffi::c_void) -> Result<[u16; DEVICE], i32> {
    type GetId = unsafe extern "system" fn(*mut core::ffi::c_void, *mut *mut u16) -> i32;
    /// QueryInterface, AddRef, Release, Activate, OpenPropertyStore, GetId
    const GET_ID: usize = 5;
    let mut text = null_mut();
    let mut id = [0u16; DEVICE];
    // SAFETY: an object of COM starts with the address of its functions. The text ends with zero and is given back.
    unsafe {
        let get_id = (*device.cast::<*const GetId>()).add(GET_ID).read();
        let r = get_id(device, &mut text);
        if r < 0 {
            return Err(r);
        }
        for (i, to) in id.iter_mut().enumerate() {
            *to = text.add(i).read();
            if *to == 0 {
                break;
            }
        }
        ffi::CoTaskMemFree(text.cast());
    }
    if id.last() == Some(&0) { Ok(id) } else { Err(TOO_LONG) }
}

/// The path of this program as the service sees it. Empty if it is unknown or too long.
pub fn own_path() -> [u16; 260] {
    let mut path = [0; 260];
    let mut n = path.len() as u32;
    // SAFETY: the process itself, and a buffer with its length.
    if unsafe { ffi::QueryFullProcessImageNameW(ffi::GetCurrentProcess(), 0, path.as_mut_ptr(), &mut n) } == 0 {
        path = [0; 260];
    }
    path
}

/// Volume and mute from the last time.
pub fn saved_volume(name: &[u16; NAME]) -> Option<(f32, bool)> {
    const READ: u32 = 1;
    let name = Some(name).filter(|n| n.last() == Some(&0))?;
    let mut key = null_mut();
    let (mut kind, mut value, mut bytes) = (0, [0u32; 2], 8);
    // SAFETY: texts that end with zero, and places for the results.
    let r = unsafe {
        if ffi::RegOpenKeyExW(CURRENT_USER, Text::<48>::new(KEY).pointer().ok()?, 0, READ, &mut key) != 0 {
            return None;
        }
        let r = ffi::RegQueryValueExW(key, name.as_ptr(), null_mut(), &mut kind, value.as_mut_ptr().cast(), &mut bytes);
        ffi::RegCloseKey(key);
        r
    };
    let [volume, mute] = value;
    Some((f32::from_bits(volume), mute != 0)).filter(|(v, _)| r == 0 && kind == BINARY && bytes == 8 && (0.0..=1.0).contains(v))
}

/// Some programs may not write there. Their volume lasts until they end.
pub fn save_volume(name: &[u16; NAME], volume: f32, mute: bool) {
    const WRITE: u32 = 2;
    let key_name = Text::<48>::new(KEY);
    let (Ok(path), Some(0)) = (key_name.pointer(), name.last()) else { return };
    let mut key = null_mut();
    let value = [volume.to_bits(), u32::from(mute)];
    // SAFETY: texts that end with zero, a place for the key, and a value with its length.
    unsafe {
        if ffi::RegCreateKeyExW(CURRENT_USER, path, 0, null(), 0, WRITE, null(), &mut key, null_mut()) == 0 {
            ffi::RegSetValueExW(key, name.as_ptr(), 0, BINARY, value.as_ptr().cast(), 8);
            ffi::RegCloseKey(key);
        }
    }
}

/// This module stays loaded until the program ends. While a module is unloaded it must not wait for another process, so a
/// connection could not be closed then.
pub fn stay_loaded() -> bool {
    const PIN: u32 = 1;
    const FROM_ADDRESS: u32 = 4;
    static HERE: u8 = 0;
    let mut module = null_mut();
    // SAFETY: an address in this module, and a place for the result.
    unsafe { ffi::GetModuleHandleExW(PIN | FROM_ADDRESS, (&raw const HERE).cast(), &mut module) != 0 }
}

/// Memory that code in C gives back with `free`. Null if there is none.
pub fn memory_for_c(bytes: usize) -> *mut core::ffi::c_void {
    // SAFETY: any number is allowed.
    unsafe { ffi::malloc(bytes) }
}
