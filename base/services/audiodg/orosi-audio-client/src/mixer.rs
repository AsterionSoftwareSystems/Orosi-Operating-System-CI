// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Sessions, as mmdevapi asks for them
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! The functions of mmdevapi_private.h that reactos_session.c has when programs do not play through the service.
#![allow(unsafe_code)]

use crate::names::{cut, volume_name};
use crate::program::with_sessions;
use core::ffi::c_void;
use core::ptr::null_mut;
use orosi_audio_proto::message::VOLUMES;
use orosi_audio_win::calls::{Connection, Failed, SessionReply, SessionRequest, SessionText, Setting, TextKind, NUMBERS};
use orosi_audio_win::lock::Lock;
use orosi_audio_win::mixer::{device_id, memory_for_c, own_path, save_volume, saved_volume};

const S_FALSE: i32 = 1;
const E_POINTER: i32 = 0x8000_4003_u32 as i32;
const INVALID_ARGUMENT: i32 = 0x8007_0057_u32 as i32;
const OUT_OF_MEMORY: i32 = 0x8007_000E_u32 as i32;
const INVALID_HANDLE: i32 = 0x8007_0006_u32 as i32;
const INVALIDATED: i32 = 0x8889_0004_u32 as i32;
const CHANNELS: usize = 32;

/// `struct reactos_audio_session_id`. The number of the session is in the first half of the GUID.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct SessionId {
    slot: u32,
    number: [u8; 8],
    rest: [u8; 8],
}

impl SessionId {
    pub fn new(n: u64) -> Self {
        Self { slot: 0, number: n.to_le_bytes(), rest: [0; 8] }
    }

    pub fn get(&self) -> u64 {
        u64::from_le_bytes(self.number)
    }
}

/// `struct reactos_audio_session_snapshot`
#[repr(C)]
pub struct Snapshot {
    guid: [u8; 16],
    group: [u8; 16],
    process_id: u32,
    state: u32,
    channels: u32,
    generation: i32,
    volume: f32,
    mute: i32,
    levels: [f32; CHANNELS],
    path: SessionText,
    name: [u16; 128],
    icon: SessionText,
    peak: f32,
    peak_tick: u32,
}

const _: () = assert!(size_of::<SessionId>() == 20 && size_of::<Snapshot>() == 1488);

/// For the next change. mmdevapi holds its own lock from here until the change is made.
static CONTEXT: Lock<[u8; 16]> = Lock::new([0; 16]);

fn context() -> [u8; 16] {
    core::mem::take(&mut *CONTEXT.lock())
}

/// The GUID that goes into the notices about the next change. Null stands for zeros, as on Windows 11.
///
/// # Safety
/// `guid` points to a GUID or is null.
#[no_mangle]
pub unsafe extern "C" fn orosi_audio_context(guid: *const [u8; 16]) {
    // SAFETY: as promised by the caller.
    *CONTEXT.lock() = unsafe { guid.as_ref() }.copied().unwrap_or_default();
}

/// mmdevapi knows a session that is gone by this code.
fn gone(e: i32) -> i32 {
    if e == INVALID_HANDLE { INVALIDATED } else { e }
}

fn code(r: Result<(), i32>) -> i32 {
    r.map_or_else(gone, |()| 0)
}

/// Never 0, which stands for "not read yet".
fn generation(version: u64) -> i32 {
    ((version & 0x3FFF_FFFF) as i32) | 0x4000_0000
}

fn snapshot(c: &Connection, session: u64, r: &SessionReply) -> Result<Snapshot, Failed> {
    let mut levels = [1.0; CHANNELS];
    levels.iter_mut().zip(r.levels).for_each(|(to, l)| *to = f32::from_bits(l));
    Ok(Snapshot {
        guid: r.guid,
        group: r.group,
        process_id: r.process_id,
        state: r.state,
        channels: r.channels,
        generation: generation(r.version),
        volume: f32::from_bits(r.volume),
        mute: i32::from(r.mute != 0),
        levels,
        path: c.session_text(session, TextKind::Path)?,
        name: cut(&c.session_text(session, TextKind::Name)?),
        icon: c.session_text(session, TextKind::Icon)?,
        peak: 0.0,
        peak_tick: 0,
    })
}

/// The program that changes a volume saves it for the other one, if it is the same user.
fn change_and_save(session: u64, setting: Setting) -> Result<(), i32> {
    let context = context();
    let (r, device, path) = with_sessions(|c| {
        c.set_session(session, setting, &context)?;
        Ok((c.read_session(session)?, c.session_text(session, TextKind::Device)?, c.session_text(session, TextKind::Path)?))
    })?;
    if r.same_user != 0 {
        if let Some(name) = volume_name(&device, &r.guid, &path) {
            save_volume(&name, f32::from_bits(r.volume), r.mute != 0);
        }
    }
    Ok(())
}

/// # Safety
/// `device` is an `IMMDevice`, `guid` points to a GUID or is null, and there are places for both results.
#[no_mangle]
pub unsafe extern "C" fn reactos_audio_session_register(device: *mut c_void, guid: *const [u8; 16], channels: u32, id: *mut SessionId, to: *mut Snapshot) -> i32 {
    if device.is_null() || id.is_null() || to.is_null() {
        return E_POINTER;
    }
    // SAFETY: as promised by the caller.
    let (device, guid) = unsafe { (device_id(device), guid.as_ref().copied().unwrap_or([0; 16])) };
    let device = match device {
        Ok(d) => d,
        Err(e) => return e,
    };
    let (volume, mute) = volume_name(&device, &guid, &own_path()).and_then(|n| saved_volume(&n)).unwrap_or((1.0, false));
    // the service keeps eight volumes, the others are 1
    let q = SessionRequest { device, guid, channels: channels.min(VOLUMES as u32), volume: volume.to_bits(), mute: u32::from(mute) };
    let r = with_sessions(|c| {
        let n = c.open_session(&q)?;
        Ok((n, snapshot(c, n, &c.read_session(n)?)?))
    });
    match r {
        Ok((n, s)) => {
            // SAFETY: as promised by the caller.
            unsafe {
                id.write(SessionId::new(n));
                to.write(s);
            }
            0
        }
        Err(e) => gone(e),
    }
}

/// # Safety
/// `device` is an `IMMDevice`, and there are places for both results. The caller gives the list back with `free`.
#[no_mangle]
pub unsafe extern "C" fn reactos_audio_session_enumerate(device: *mut c_void, ids: *mut *mut SessionId, count: *mut i32) -> i32 {
    /// as many as the service has
    const MOST: usize = 256;
    if device.is_null() || ids.is_null() || count.is_null() {
        return E_POINTER;
    }
    // SAFETY: as promised by the caller.
    let device = unsafe {
        ids.write(null_mut());
        count.write(0);
        device_id(device)
    };
    let device = match device {
        Ok(d) => d,
        Err(e) => return e,
    };
    let r = with_sessions(|c| {
        let (mut all, mut n, mut after) = ([0u64; MOST], 0usize, 0);
        loop {
            let (some, got) = c.sessions(&device, after)?;
            for s in some.iter().take(got) {
                if let Some(to) = all.get_mut(n) {
                    *to = *s;
                    n = n.saturating_add(1);
                }
                after = *s;
            }
            if got < NUMBERS || n >= MOST {
                return Ok((all, n));
            }
        }
    });
    let (all, n) = match r {
        Ok(v) => v,
        Err(e) => return e,
    };
    if n == 0 {
        return 0;
    }
    let list = memory_for_c(n.saturating_mul(size_of::<SessionId>())).cast::<SessionId>();
    if list.is_null() {
        return OUT_OF_MEMORY;
    }
    // SAFETY: new memory for that many, and places as promised by the caller.
    unsafe {
        for (i, s) in all.iter().take(n).enumerate() {
            list.add(i).write(SessionId::new(*s));
        }
        ids.write(list);
        count.write(n as i32);
    }
    0
}

/// S_FALSE if nothing is new since `known`.
///
/// # Safety
/// `id` came from here, and there is a place for the result.
#[no_mangle]
pub unsafe extern "C" fn reactos_audio_session_read(id: *const SessionId, known: i32, to: *mut Snapshot) -> i32 {
    // SAFETY: as promised by the caller.
    let Some(n) = (unsafe { id.as_ref() }).filter(|_| !to.is_null()).map(SessionId::get) else { return E_POINTER };
    let r = with_sessions(|c| {
        let r = c.read_session(n)?;
        if generation(r.version) == known { Ok(None) } else { snapshot(c, n, &r).map(Some) }
    });
    match r {
        Ok(Some(s)) => {
            // SAFETY: as promised by the caller.
            unsafe { to.write(s) };
            0
        }
        Ok(None) => S_FALSE,
        Err(e) => gone(e),
    }
}

/// # Safety
/// `text` ends with zero.
unsafe fn copy<const N: usize>(text: *const u16) -> SessionText {
    let mut units = [0; N];
    for (i, to) in units.iter_mut().enumerate() {
        // SAFETY: as promised by the caller, it is not read behind its zero.
        *to = unsafe { text.add(i).read() };
        if *to == 0 {
            break;
        }
    }
    cut(&cut::<N>(&units))
}

/// # Safety
/// `id` came from here. Each text ends with zero or is null.
#[no_mangle]
pub unsafe extern "C" fn reactos_audio_session_set_strings(id: *const SessionId, name: *const u16, icon: *const u16) -> i32 {
    // SAFETY: as promised by the caller.
    let Some(n) = (unsafe { id.as_ref() }).map(SessionId::get) else { return E_POINTER };
    // SAFETY: as promised by the caller. They are cut off as in reactos_session.c.
    let (name, icon) = unsafe { ((!name.is_null()).then(|| copy::<128>(name)), (!icon.is_null()).then(|| copy::<260>(icon))) };
    let context = context();
    code(with_sessions(|c| {
        if let Some(t) = &name {
            c.set_session_text(n, TextKind::Name, t, &context)?;
        }
        icon.as_ref().map_or(Ok(()), |t| c.set_session_text(n, TextKind::Icon, t, &context))
    }))
}

/// # Safety
/// `id` came from here.
#[no_mangle]
pub unsafe extern "C" fn reactos_audio_session_set_master(id: *const SessionId, level: f32) -> i32 {
    // SAFETY: as promised by the caller.
    unsafe { id.as_ref() }.map_or(E_POINTER, |id| code(change_and_save(id.get(), Setting::Volume(level))))
}

/// # Safety
/// `id` came from here.
#[no_mangle]
pub unsafe extern "C" fn reactos_audio_session_set_mute(id: *const SessionId, mute: i32) -> i32 {
    // SAFETY: as promised by the caller.
    unsafe { id.as_ref() }.map_or(E_POINTER, |id| code(change_and_save(id.get(), Setting::Mute(mute != 0))))
}

/// # Safety
/// `id` came from here.
#[no_mangle]
pub unsafe extern "C" fn reactos_audio_session_set_channel(id: *const SessionId, channel: u32, level: f32) -> i32 {
    // SAFETY: as promised by the caller.
    let Some(n) = (unsafe { id.as_ref() }).map(SessionId::get) else { return E_POINTER };
    let context = context();
    code(with_sessions(|c| c.set_session(n, Setting::Channel(channel, level), &context)))
}

/// # Safety
/// `id` came from here, and `group` is a GUID.
#[no_mangle]
pub unsafe extern "C" fn orosi_audio_set_group(id: *const SessionId, group: *const [u8; 16]) -> i32 {
    // SAFETY: as promised by the caller.
    let (Some(n), Some(group)) = (unsafe { (id.as_ref().map(SessionId::get), group.as_ref()) }) else { return E_POINTER };
    let context = context();
    code(with_sessions(|c| c.set_session(n, Setting::Group(*group), &context)))
}

/// # Safety
/// `id` came from here, and there are `count` volumes.
#[no_mangle]
pub unsafe extern "C" fn reactos_audio_session_set_channels(id: *const SessionId, count: u32, levels: *const f32) -> i32 {
    // SAFETY: as promised by the caller.
    let Some(n) = (unsafe { id.as_ref() }).filter(|_| !levels.is_null()).map(SessionId::get) else { return E_POINTER };
    if count as usize > VOLUMES {
        return INVALID_ARGUMENT;
    }
    let mut all = [1.0; VOLUMES];
    for (i, to) in all.iter_mut().enumerate().take(count as usize) {
        // SAFETY: as promised by the caller.
        *to = unsafe { levels.add(i).read() };
    }
    let context = context();
    code(with_sessions(|c| {
        if c.read_session(n)?.channels != count {
            return Err(Failed::Refused(INVALID_ARGUMENT));
        }
        c.set_session(n, Setting::Channels(all), &context)
    }))
}

/// The service knows the state from its own streams, but not from recordings and from streams that play alone.
///
/// # Safety
/// `id` came from here.
#[no_mangle]
pub unsafe extern "C" fn reactos_audio_session_set_state(id: *const SessionId, state: u32) -> i32 {
    const ACTIVE: u32 = 1;
    // SAFETY: as promised by the caller.
    unsafe { id.as_ref() }.map_or(E_POINTER, |id| code(with_sessions(|c| c.set_session(id.get(), Setting::Elsewhere(state == ACTIVE), &[0; 16]))))
}

/// The engine measures the peak itself.
#[no_mangle]
pub extern "C" fn reactos_audio_session_set_peak(_: *const SessionId, _: f32) -> i32 {
    0
}

/// The peaks of a session, or without one those of the device. Nothing plays there: `channels` is 0.
///
/// # Safety
/// `id` came from here or is null, `device` is one of mmdevapi or null, and there are places for the results.
#[no_mangle]
pub unsafe extern "C" fn orosi_audio_levels(id: *const SessionId, device: *mut c_void, channels: *mut u32, peaks: *mut [f32; VOLUMES]) -> i32 {
    // SAFETY: as promised by the caller.
    let session = unsafe { id.as_ref() }.map_or(0, SessionId::get);
    if channels.is_null() || peaks.is_null() || (session == 0 && device.is_null()) {
        return E_POINTER;
    }
    // SAFETY: as promised by the caller.
    unsafe {
        channels.write(0);
        peaks.write([0.0; VOLUMES]);
    }
    let name = if session != 0 {
        [0; 64]
    } else {
        // SAFETY: as promised by the caller.
        match unsafe { device_id(device) } {
            Ok(d) => d,
            Err(e) => return e,
        }
    };
    code(with_sessions(|c| c.levels(session, &name)).map(|(n, p)| {
        // SAFETY: as promised by the caller.
        unsafe {
            channels.write(n);
            peaks.write(p);
        }
    }))
}

/// Called when mmdevapi is unloaded. That happens only if there never was a session.
#[no_mangle]
pub extern "C" fn reactos_audio_sessions_shutdown() {}
