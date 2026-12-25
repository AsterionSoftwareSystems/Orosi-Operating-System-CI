// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Notices about sessions, as mmdevapi asks for them
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! One thread of the program waits for the service, asks what is new, and calls the objects of the program. No lock is held
//! then, so they may call everything. Measured on Windows 11 and done the same way: an object that is registered twice is
//! called twice, to unregister does not wait for a call that runs, and a control that is released takes its objects along.
#![allow(unsafe_code)]

use crate::mixer::SessionId;
use crate::notices::{differences, Notice, View};
use crate::program::{with_sessions, NEWS};
use core::ffi::c_void;
use core::ptr::null_mut;
use orosi_audio_win::calls::{SessionReply, TextKind, NUMBERS};
use orosi_audio_win::handle::Event;
use orosi_audio_win::listeners::{give_back, tell_created, use_com, Events, Object};
use orosi_audio_win::lock::Lock;
use orosi_audio_win::mixer::device_id;
use orosi_audio_win::thread::Thread;
use orosi_audio_win::wait::{program_is_ending, wait};

const E_POINTER: i32 = 0x8000_4003_u32 as i32;
const OUT_OF_MEMORY: i32 = 0x8007_000E_u32 as i32;
const INVALID_HANDLE: i32 = 0x8007_0006_u32 as i32;
const NOT_FOUND: i32 = 0x8007_0490_u32 as i32;
const INACTIVE: u32 = 0;
const ACTIVE: u32 = 1;
const EXPIRED: u32 = 2;

extern "C" {
    /// in session.c: an `IAudioSessionControl` for a session on this device
    fn orosi_audio_session_object(id: *const SessionId, device: *mut c_void, control: *mut *mut c_void) -> i32;
}

struct Watch {
    number: u64,
    /// only compared
    control: usize,
    events: Events,
    session: u64,
    seen: View,
    /// the session is gone
    over: bool,
}

struct Manager {
    number: u64,
    /// only compared
    manager: usize,
    listener: Object,
    device: Object,
    id: [u16; 64],
    /// The last session that the program knows. `None`: it has not asked for the list yet, and until then Windows 11 tells
    /// it nothing.
    last: Option<u64>,
}

struct All {
    watches: [Option<Watch>; 256],
    managers: [Option<Manager>; 16],
    last: u64,
}

static ALL: Lock<All> = Lock::new(All { watches: [const { None }; 256], managers: [const { None }; 16], last: 0 });
static STARTED: Lock<bool> = Lock::new(false);

fn view(r: &SessionReply) -> View {
    View {
        version: r.version,
        state: r.state,
        channels: r.channels,
        volume: f32::from_bits(r.volume),
        mute: r.mute != 0,
        levels: r.levels.map(f32::from_bits),
        group: r.group,
        names: r.names,
        icons: r.icons,
        volumes: r.volumes,
        level_sets: r.level_sets,
        level_set: r.level_set,
        context: r.context,
        context_from: r.context_from,
    }
}

/// Starts the thread if there is none, and lets it look at everything.
fn begin() -> Result<(), i32> {
    let mut started = STARTED.lock();
    if NEWS.get().is_none() {
        let _ = NEWS.set(Event::new().map_err(|_| OUT_OF_MEMORY)?);
    }
    let news = NEWS.get().ok_or(OUT_OF_MEMORY)?;
    if !*started {
        with_sessions(|c| c.session_notices(news))?;
        Thread::start(run).map_err(|_| OUT_OF_MEMORY)?;
        *started = true;
    }
    news.set();
    Ok(())
}

fn run() {
    use_com();
    let Some(news) = NEWS.get() else { return };
    loop {
        wait(news, u32::MAX);
        if program_is_ending() {
            return;
        }
        let mut after = 0;
        while let Some((number, events, session, seen)) = next_watch(after) {
            after = number;
            if let Some(events) = events {
                look(number, &events, session, &seen);
            }
        }
        let mut after = 0;
        while let Some((number, objects, id, last)) = next_manager(after) {
            after = number;
            if let (Some(listener), Some(device)) = objects {
                look_for_new(number, &listener, &device, &id, last);
            }
        }
    }
}

type NextWatch = (u64, Option<Events>, u64, View);

fn next_watch(after: u64) -> Option<NextWatch> {
    let all = ALL.lock();
    let w = all.watches.iter().flatten().filter(|w| w.number > after && !w.over).min_by_key(|w| w.number)?;
    Some((w.number, w.events.share(), w.session, w.seen))
}

type NextManager = (u64, (Option<Object>, Option<Object>), [u16; 64], u64);

fn next_manager(after: u64) -> Option<NextManager> {
    let all = ALL.lock();
    let m = all.managers.iter().flatten().filter(|m| m.number > after && m.last.is_some()).min_by_key(|m| m.number)?;
    Some((m.number, (m.listener.share(), m.device.share()), m.id, m.last?))
}

/// `false` if it has been unregistered.
fn change_watch(number: u64, f: impl FnOnce(&mut Watch)) -> bool {
    ALL.lock().watches.iter_mut().flatten().find(|w| w.number == number).map(f).is_some()
}

fn look(number: u64, events: &Events, session: u64, seen: &View) {
    let r = with_sessions(|c| {
        let new = view(&c.read_session(session)?);
        if new.version == seen.version {
            return Ok(None);
        }
        let text = |differs: bool, kind| if differs { c.session_text(session, kind) } else { Ok([0; 260]) };
        Ok(Some((new, text(new.names != seen.names, TextKind::Name)?, text(new.icons != seen.icons, TextKind::Icon)?)))
    });
    let (new, name, icon) = match r {
        Ok(Some(v)) => v,
        Err(INVALID_HANDLE) => {
            if change_watch(number, |w| w.over = true) {
                // As on Windows 11: a session that played when its program ended becomes inactive first.
                if seen.state == ACTIVE {
                    events.state(INACTIVE);
                }
                events.state(EXPIRED);
            }
            return;
        }
        _ => return,
    };
    if !change_watch(number, |w| w.seen = new) {
        return;
    }
    let (all, context) = differences(seen, &new);
    for n in all.into_iter().flatten() {
        match n {
            Notice::Volume => events.volume(new.volume, new.mute, &context),
            Notice::Level(channel) => events.levels(new.channels, new.levels, channel, &context),
            Notice::Name => events.name(&name, &context),
            Notice::Icon => events.icon(&icon, &context),
            Notice::Group => events.group(&new.group, &context),
            Notice::State => {
                if seen.state == ACTIVE && new.state == EXPIRED {
                    events.state(INACTIVE);
                }
                events.state(new.state)
            }
        }
    }
}

fn look_for_new(number: u64, listener: &Object, device: &Object, id: &[u16; 64], mut last: u64) {
    loop {
        let Ok((some, n)) = with_sessions(|c| c.sessions(id, last)) else { return };
        for s in some.iter().take(n) {
            last = *s;
            if ALL.lock().managers.iter_mut().flatten().find(|m| m.number == number).map(|m| m.last = Some(last)).is_none() {
                return;
            }
            let mut control = null_mut();
            // SAFETY: a number of the service, a device that `device` keeps, and a place for the result.
            if unsafe { orosi_audio_session_object(&SessionId::new(*s), device.pointer(), &mut control) } < 0 {
                continue;
            }
            // SAFETY: a new object, whose only reference is given back afterwards.
            unsafe {
                tell_created(listener, control);
                give_back(control);
            }
        }
        if n < NUMBERS {
            return;
        }
    }
}

/// The last session on this device.
fn newest(id: &[u16; 64]) -> Result<u64, i32> {
    with_sessions(|c| {
        let mut last = 0;
        loop {
            let (some, n) = c.sessions(id, last)?;
            last = some.iter().take(n).last().copied().unwrap_or(last);
            if n < NUMBERS {
                return Ok(last);
            }
        }
    })
}

fn code(r: Result<(), i32>) -> i32 {
    r.map_or_else(|e| e, |()| 0)
}

/// IAudioSessionControl::RegisterAudioSessionNotification. `control` stands for the object that was asked.
///
/// # Safety
/// `id` came from here, and `events` is an `IAudioSessionEvents`; both may be null.
#[no_mangle]
pub unsafe extern "C" fn orosi_audio_watch(control: *const c_void, id: *const SessionId, events: *mut c_void) -> i32 {
    // SAFETY: as promised by the caller.
    let (Some(session), Some(events)) = (unsafe { (id.as_ref().map(SessionId::get), Events::of(events)) }) else { return E_POINTER };
    let seen = match with_sessions(|c| c.read_session(session)) {
        Ok(r) => view(&r),
        Err(e) => return e,
    };
    let mut all = ALL.lock();
    let number = all.last.wrapping_add(1);
    // dropped after the lock
    let full = match all.watches.iter_mut().find(|w| w.is_none()) {
        Some(place) => {
            *place = Some(Watch { number, control: control as usize, events, session, seen, over: false });
            None
        }
        None => Some(events),
    };
    all.last = number;
    drop(all);
    if full.is_some() {
        return OUT_OF_MEMORY;
    }
    // it also looks at what has changed since `seen`
    let r = begin();
    if r.is_err() {
        let gone = take_watch(|w| w.number == number);
        drop(gone);
    }
    code(r)
}

fn take_watch(f: impl Fn(&Watch) -> bool) -> Option<Watch> {
    ALL.lock().watches.iter_mut().find_map(|w| w.take_if(|w| f(w)))
}

/// IAudioSessionControl::UnregisterAudioSessionNotification
#[no_mangle]
pub extern "C" fn orosi_audio_unwatch(control: *const c_void, events: *const c_void) -> i32 {
    if events.is_null() {
        return E_POINTER;
    }
    let gone = take_watch(|w| w.control == control as usize && w.events.pointer().cast_const() == events);
    if gone.is_some() { 0 } else { NOT_FOUND }
}

/// The control is released for the last time.
#[no_mangle]
pub extern "C" fn orosi_audio_unwatch_all(control: *const c_void) {
    while let Some(gone) = take_watch(|w| w.control == control as usize) {
        drop(gone);
    }
}

/// IAudioSessionManager2::RegisterSessionNotification. `listed`: the program has asked this manager for the list before.
///
/// # Safety
/// `device` is an `IMMDevice`, and `listener` is an `IAudioSessionNotification`; both may be null.
#[no_mangle]
pub unsafe extern "C" fn orosi_audio_watch_new(manager: *const c_void, device: *mut c_void, listener: *mut c_void, listed: i32) -> i32 {
    // SAFETY: as promised by the caller.
    let (Some(listener), Some(device)) = (unsafe { (Object::of(listener), Object::of(device)) }) else { return E_POINTER };
    // SAFETY: as promised by the caller.
    let id = match unsafe { device_id(device.pointer()) } {
        Ok(id) => id,
        Err(e) => return e,
    };
    let last = match (listed != 0).then(|| newest(&id)).transpose() {
        Ok(l) => l,
        Err(e) => return e,
    };
    let mut all = ALL.lock();
    let number = all.last.wrapping_add(1);
    let new = Manager { number, manager: manager as usize, listener, device, id, last };
    let full = match all.managers.iter_mut().find(|m| m.is_none()) {
        Some(place) => {
            *place = Some(new);
            None
        }
        None => Some(new),
    };
    all.last = number;
    drop(all);
    if full.is_some() {
        return OUT_OF_MEMORY;
    }
    let r = begin();
    if r.is_err() {
        let gone = take_manager(|m| m.number == number);
        drop(gone);
    }
    code(r)
}

fn take_manager(f: impl Fn(&Manager) -> bool) -> Option<Manager> {
    ALL.lock().managers.iter_mut().find_map(|m| m.take_if(|m| f(m)))
}

/// IAudioSessionManager2::UnregisterSessionNotification
#[no_mangle]
pub extern "C" fn orosi_audio_unwatch_new(manager: *const c_void, listener: *const c_void) -> i32 {
    if listener.is_null() {
        return E_POINTER;
    }
    let gone = take_manager(|m| m.manager == manager as usize && m.listener.pointer().cast_const() == listener);
    if gone.is_some() { 0 } else { NOT_FOUND }
}

/// The manager is released for the last time.
#[no_mangle]
pub extern "C" fn orosi_audio_unwatch_new_all(manager: *const c_void) {
    while let Some(gone) = take_manager(|m| m.manager == manager as usize) {
        drop(gone);
    }
}

/// The program asks this manager for the list, so from now on it hears about new sessions.
#[no_mangle]
pub extern "C" fn orosi_audio_listed(manager: *const c_void) {
    let waiting = |m: &&mut Manager| m.manager == manager as usize && m.last.is_none();
    let id = ALL.lock().managers.iter_mut().flatten().find(waiting).map(|m| m.id);
    let Some(last) = id.and_then(|id| newest(&id).ok()) else { return };
    ALL.lock().managers.iter_mut().flatten().filter(waiting).for_each(|m| m.last = Some(last));
}
