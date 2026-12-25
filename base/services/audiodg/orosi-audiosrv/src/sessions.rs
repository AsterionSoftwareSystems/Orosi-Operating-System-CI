// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Sessions: the streams of a program that share a volume
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! A session is one row in the volume mixer. It belongs to one program and one device. Programs in the same Windows session may
//! see it and change its volume, also those of other users, as on Windows 11. For everybody else it does not exist: a number
//! that is wrong and one that is forbidden get the same answer.
//!
//! The table also knows the streams, because what the engine gets is the volume of a stream times that of its session.

use crate::limits::{Limits, Use, Who, SESSIONS, SESSION_SHARES, STREAMS};

pub const CHANNELS: usize = 8;
const ALL: u32 = u32::MAX;
pub type Guid = [u8; 16];

/// Text of a fixed greatest length, without a zero at the end.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Text<const N: usize> {
    units: [u16; N],
    length: usize,
}

impl<const N: usize> Text<N> {
    pub const EMPTY: Self = Self { units: [0; N], length: 0 };

    /// Ends at the first zero. `None` if it does not fit.
    pub fn new(s: &[u16]) -> Option<Self> {
        let s = s.split(|u| *u == 0).next().unwrap_or_default();
        let mut t = Self::EMPTY;
        t.units.get_mut(..s.len())?.copy_from_slice(s);
        t.length = s.len();
        Some(t)
    }

    pub fn get(&self) -> &[u16] {
        self.units.get(..self.length).unwrap_or_default()
    }
}

pub type Device = Text<64>;
pub type Path = Text<260>;
pub type Name = Text<128>;

/// A volume from 0 to 1.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Level(f32);

impl Level {
    pub const FULL: Self = Self(1.0);

    pub fn new(v: f32) -> Option<Self> {
        (0.0..=1.0).contains(&v).then_some(Self(v))
    }

    pub const fn get(self) -> f32 {
        self.0
    }
}

/// Other programs open what a program names as its icon. A path to another computer or to a device would make them send
/// their name there or wait. They still have to look at the drive themselves.
fn is_on_network(path: &[u16]) -> bool {
    let is = |u: &u16, set: &[u8]| set.iter().any(|c| u16::from(*c) == *u);
    let mut rest = path.iter().skip_while(|u| is(u, b"@\" \t")).take(2);
    let slash = rest.next().is_some_and(|u| is(u, b"\\/"));
    slash && rest.next().is_some_and(|u| is(u, b"\\/?"))
}

/// Who asks, as far as sessions need it.
#[derive(Clone, Copy)]
pub struct Asker<'a> {
    pub who: Who<'a>,
    pub windows_session: u32,
    /// may look at other programs, too
    pub others: bool,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum State {
    Inactive,
    Active,
}

/// Whose session is new, different or gone.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct News {
    process: u64,
    windows_session: u32,
}

impl News {
    pub fn is_for(&self, a: &Asker) -> bool {
        self.process == a.who.process || a.others && self.windows_session == a.windows_session
    }
}

/// What a program says about a session that it opens.
pub struct Wanted {
    pub device: Device,
    pub guid: Guid,
    pub channels: usize,
    /// from the last time, kept by the program
    pub master: Level,
    pub mute: bool,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Change {
    Master(Level),
    Mute(bool),
    Channel(usize, Level),
    /// for the first channels, as many as the session has
    Channels([Level; CHANNELS]),
    Name(Name),
    Icon(Path),
    Group(Guid),
    /// it plays or records without the service
    Elsewhere(bool),
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Error {
    /// not there, or not for this program
    Unknown,
    /// an own session, but this value does not fit
    Value,
    Full,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Session {
    pub number: u64,
    pub process_id: u32,
    pub device: Device,
    pub guid: Guid,
    pub group: Guid,
    pub channels: usize,
    pub master: Level,
    pub mute: bool,
    pub levels: [Level; CHANNELS],
    pub path: Path,
    pub name: Name,
    pub icon: Path,
    /// grows with every change
    pub version: u64,
    /// how often each has been set
    pub names: u32,
    pub icons: u32,
    pub volumes: u32,
    pub level_sets: u32,
    /// the channel that was set last, `ALL` for all of them
    pub level_set: u32,
    /// from the program that changed it last, and from which version on all changes had the same
    pub context: Guid,
    pub context_from: u64,
    /// the version that programs have been told about
    told: u64,
    process: u64,
    windows_session: u32,
    /// the number of the device of its streams, known from the first one on
    plays_on: Option<u32>,
    elsewhere: bool,
    state: State,
}

impl Session {
    /// The number of the program that it belongs to.
    pub const fn owner(&self) -> u64 {
        self.process
    }

    const FREE: Self = Self {
        number: 0,
        process_id: 0,
        device: Device::EMPTY,
        guid: [0; 16],
        group: [0; 16],
        channels: 0,
        master: Level(0.0),
        mute: false,
        levels: [Level(0.0); CHANNELS],
        path: Path::EMPTY,
        name: Name::EMPTY,
        icon: Path::EMPTY,
        version: 0,
        names: 0,
        icons: 0,
        volumes: 0,
        level_sets: 0,
        level_set: 0,
        context: [0; 16],
        context_from: 0,
        told: 0,
        process: 0,
        windows_session: 0,
        plays_on: None,
        elsewhere: false,
        state: State::Inactive,
    };

    pub const fn state(&self) -> State {
        self.state
    }

    /// What the engine multiplies each channel with.
    pub fn factors(&self) -> [f32; CHANNELS] {
        let all = if self.mute { 0.0 } else { self.master.get() };
        self.levels.map(|l| all * l.get())
    }

    fn is_for(&self, a: &Asker) -> bool {
        self.process == a.who.process
            || a.others && self.windows_session == a.windows_session
    }
}

#[derive(Clone, Copy)]
struct Stream {
    number: u64,
    process: u64,
    device: u32,
    /// 0: none
    session: u64,
    own: [Level; CHANNELS],
    running: bool,
    /// the engine has these volumes
    sent: bool,
}

pub struct Sessions {
    /// number 0: free. All zero at the start, so that the table takes no room in the file
    places: [Session; SESSIONS],
    streams: [Option<Stream>; STREAMS],
    limits: Limits<SESSIONS>,
    last: u64,
}

impl Sessions {
    pub const fn new() -> Self {
        Self { places: [Session::FREE; SESSIONS], streams: [const { None }; STREAMS], limits: Limits::new(&SESSION_SHARES), last: 0 }
    }

    /// Numbers begin after this one. So a number from before a restart of the service never fits a new session.
    pub fn begin_after(&mut self, number: u64) {
        self.last = self.last.max(number);
    }

    /// The program's session with this GUID on this device, a new one if there is none. `process_id`, `path` and `group` are
    /// what the service knows, not what the program says.
    pub fn open(&mut self, a: &Asker, w: &Wanted, process_id: u32, path: Path, group: Guid) -> Result<u64, Error> {
        if w.channels > CHANNELS || w.device.get().is_empty() {
            return Err(Error::Value);
        }
        if let Some(s) = self.places.iter_mut().filter(|s| s.number != 0).find(|s| s.process == a.who.process && s.guid == w.guid && s.device == w.device) {
            if s.channels < w.channels {
                s.channels = w.channels;
                s.version = s.version.wrapping_add(1);
            }
            return Ok(s.number);
        }
        let place = self.places.iter_mut().find(|s| s.number == 0).ok_or(Error::Full)?;
        let number = self.last.checked_add(1).ok_or(Error::Full)?;
        self.limits.take(number, a.who, Use::default()).map_err(|_| Error::Full)?;
        self.last = number;
        *place = Session {
            number,
            process_id,
            device: w.device,
            guid: w.guid,
            group,
            channels: w.channels,
            master: w.master,
            mute: w.mute,
            levels: [Level::FULL; CHANNELS],
            path,
            name: Name::EMPTY,
            icon: Path::EMPTY,
            version: 1,
            names: 0,
            icons: 0,
            volumes: 0,
            level_sets: 0,
            level_set: 0,
            context: [0; 16],
            context_from: 0,
            told: 0,
            process: a.who.process,
            windows_session: a.windows_session,
            plays_on: None,
            elsewhere: false,
            state: State::Inactive,
        };
        Ok(number)
    }

    pub fn read(&self, a: &Asker, number: u64) -> Result<&Session, Error> {
        self.places.iter().filter(|s| s.number != 0).find(|s| s.number == number && s.is_for(a)).ok_or(Error::Unknown)
    }

    /// The numbers after `after`, in order. Fewer than `out` holds: that was all.
    pub fn list(&self, a: &Asker, device: &Device, after: u64, out: &mut [u64]) -> usize {
        let (mut n, mut after) = (0usize, after);
        for o in out {
            let next = self.places.iter().filter(|s| s.number != 0).filter(|s| s.number > after && s.device == *device && s.is_for(a)).map(|s| s.number).min();
            let Some(next) = next else { break };
            *o = next;
            after = next;
            n = n.saturating_add(1);
        }
        n
    }

    /// Says whether something is different now. Name, icon and group are only for the program itself.
    /// `context` is what the program wants to find in the notice.
    pub fn change(&mut self, a: &Asker, number: u64, change: &Change, context: Guid) -> Result<bool, Error> {
        let s = self.places.iter_mut().filter(|s| s.number != 0).find(|s| s.number == number && s.is_for(a)).ok_or(Error::Unknown)?;
        let own = s.process == a.who.process;
        let before = *s;
        match *change {
            // a volume that is set again is told again, a mute is not: measured on Windows 11
            Change::Master(l) => {
                s.master = l;
                s.volumes = s.volumes.wrapping_add(1);
            }
            Change::Mute(m) => {
                s.volumes = s.volumes.wrapping_add(u32::from(s.mute != m));
                s.mute = m;
            }
            Change::Channel(n, l) => {
                let channels = s.channels;
                *s.levels.get_mut(n).filter(|_| n < channels).ok_or(Error::Value)? = l;
                (s.level_sets, s.level_set) = (s.level_sets.wrapping_add(1), n as u32);
            }
            Change::Channels(all) => {
                for (to, from) in s.levels.iter_mut().zip(all).take(s.channels) {
                    *to = from;
                }
                (s.level_sets, s.level_set) = (s.level_sets.wrapping_add(1), ALL);
            }
            Change::Name(t) if own => {
                s.names = s.names.wrapping_add(u32::from(s.name != t));
                s.name = t;
            }
            Change::Icon(t) if own && is_on_network(t.get()) => return Err(Error::Value),
            Change::Icon(t) if own => {
                s.icons = s.icons.wrapping_add(u32::from(s.icon != t));
                s.icon = t;
            }
            Change::Group(g) if own => s.group = g,
            Change::Elsewhere(e) if own => {
                let state = s.state;
                s.elsewhere = e;
                self.count(number);
                return Ok(self.places.iter().any(|s| s.number == number && s.state != state));
            }
            Change::Name(_) | Change::Icon(_) | Change::Group(_) | Change::Elsewhere(_) => return Err(Error::Unknown),
        }
        let changed = *s != before;
        if changed {
            s.version = s.version.wrapping_add(1);
            if s.context != context {
                (s.context, s.context_from) = (context, s.version);
            }
            if s.factors() != before.factors() {
                self.streams.iter_mut().flatten().filter(|e| e.session == number).for_each(|e| e.sent = false);
            }
        }
        Ok(changed)
    }

    /// A new stream of this program on this device, without a session.
    pub fn add_stream(&mut self, process: u64, number: u64, device: u32) -> Result<(), Error> {
        let place = self.streams.iter_mut().find(|e| e.is_none()).ok_or(Error::Full)?;
        *place = Some(Stream { number, process, device, session: 0, own: [Level::FULL; CHANNELS], running: false, sent: false });
        Ok(())
    }

    /// The stream belongs to this session from now on. Both are the program's own, and all streams of a session play on one
    /// device.
    pub fn join(&mut self, process: u64, number: u64, session: u64) -> Result<(), Error> {
        let e = self.streams.iter_mut().flatten().find(|e| e.number == number && e.process == process).ok_or(Error::Unknown)?;
        let s = self.places.iter_mut().find(|s| s.number == session && session != 0 && s.process == process).ok_or(Error::Unknown)?;
        if *s.plays_on.get_or_insert(e.device) != e.device {
            return Err(Error::Value);
        }
        let before = core::mem::replace(&mut e.session, session);
        e.sent = false;
        self.count(before);
        self.count(session);
        Ok(())
    }

    /// For every stream: whether it runs. A stream can end without the program, for example with its device.
    pub fn look(&mut self, runs: impl Fn(u64, u64) -> bool) {
        for i in 0..STREAMS {
            let Some(Some(e)) = self.streams.get_mut(i) else { continue };
            let now = runs(e.process, e.number);
            if core::mem::replace(&mut e.running, now) != now {
                let session = e.session;
                self.count(session);
            }
        }
    }

    /// Does nothing for one that is not there.
    pub fn remove_stream(&mut self, process: u64, number: u64) {
        for p in &mut self.streams {
            if let Some(e) = p.take_if(|e| e.number == number && e.process == process) {
                self.count(e.session);
                return;
            }
        }
    }

    pub fn runs(&mut self, process: u64, number: u64, running: bool) {
        if let Some(e) = self.stream(process, number) {
            e.running = running;
            let session = e.session;
            self.count(session);
        }
    }

    /// The volumes of the stream alone.
    pub fn volumes(&mut self, process: u64, number: u64, own: [Level; CHANNELS]) -> Result<(), Error> {
        let e = self.stream(process, number).ok_or(Error::Unknown)?;
        (e.own, e.sent) = (own, false);
        Ok(())
    }

    /// What the engine has to get for this stream, if it does not have it yet. Counts as sent until `not_sent`.
    pub fn to_send(&mut self, process: u64, number: u64) -> Option<[f32; CHANNELS]> {
        let e = self.streams.iter_mut().flatten().find(|e| e.number == number && e.process == process && !e.sent)?;
        e.sent = true;
        let factors = self.places.iter().filter(|s| s.number != 0).find(|s| s.number == e.session).map_or([1.0; CHANNELS], Session::factors);
        let mut out = [0.0; CHANNELS];
        for ((o, own), f) in out.iter_mut().zip(e.own).zip(factors) {
            *o = own.get() * f;
        }
        Some(out)
    }

    pub fn not_sent(&mut self, process: u64, number: u64) {
        if let Some(e) = self.stream(process, number) {
            e.sent = false;
        }
    }

    /// The next stream after `after` that waits for `to_send`: its program and its number.
    pub fn waiting(&self, after: u64) -> Option<(u64, u64)> {
        self.streams.iter().flatten().filter(|e| !e.sent && e.number > after).min_by_key(|e| e.number).map(|e| (e.process, e.number))
    }

    /// The peaks of a session before its volumes, each the largest of all its streams, and for how many channels.
    pub fn levels(&self, a: &Asker, number: u64, of: impl Fn(u64) -> Option<[f32; CHANNELS]>) -> Result<(usize, [f32; CHANNELS]), Error> {
        let s = self.read(a, number)?;
        let mut all = [0.0f32; CHANNELS];
        for p in self.streams.iter().flatten().filter(|e| e.session == number && e.running).filter_map(|e| of(e.number)) {
            all.iter_mut().zip(p).for_each(|(a, p)| *a = a.max(p));
        }
        Ok((s.channels, all))
    }

    /// A stream that plays on this device, whoever plays it.
    pub fn plays_on(&self, device: &Device) -> Option<u64> {
        let s = self.places.iter().find(|s| s.number != 0 && s.device == *device && s.plays_on.is_some())?;
        self.streams.iter().flatten().find(|e| e.running && Some(e.device) == s.plays_on).map(|e| e.number)
    }

    /// Something that nobody has been told about yet.
    pub fn news(&mut self) -> Option<News> {
        let s = self.places.iter_mut().filter(|s| s.number != 0).find(|s| s.told != s.version)?;
        s.told = s.version;
        Some(News { process: s.process, windows_session: s.windows_session })
    }

    /// The program has ended. Says so if it had sessions.
    pub fn end_of(&mut self, process: u64) -> Option<News> {
        let mut news = None;
        for p in &mut self.places {
            if p.number != 0 && p.process == process {
                news = Some(News { process, windows_session: p.windows_session });
                self.limits.give_back(p.number);
                *p = Session::FREE;
            }
        }
        for p in &mut self.streams {
            p.take_if(|e| e.process == process);
        }
        news
    }

    fn stream(&mut self, process: u64, number: u64) -> Option<&mut Stream> {
        self.streams.iter_mut().flatten().find(|e| e.number == number && e.process == process)
    }

    /// Looks at the streams of a session again. One without streams stays inactive until its program ends, as on Windows 11.
    fn count(&mut self, session: u64) {
        let plays = self.streams.iter().flatten().any(|e| e.session == session && e.running);
        if let Some(s) = self.places.iter_mut().filter(|s| s.number != 0).find(|s| s.number == session) {
            let state = if plays || s.elsewhere { State::Active } else { State::Inactive };
            if s.state != state {
                s.state = state;
                s.version = s.version.wrapping_add(1);
            }
        }
    }
}

impl Default for Sessions {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::boxed::Box;
    use std::vec::Vec;

    fn text<const N: usize>(s: &str) -> Text<N> {
        Text::new(&s.encode_utf16().collect::<Vec<_>>()).unwrap()
    }

    fn asker(process: u64, user: &[u8], windows_session: u32, others: bool) -> Asker<'_> {
        Asker { who: Who { process, user, weak: !others }, windows_session, others }
    }

    fn wanted(device: &str, guid: u8) -> Wanted {
        Wanted { device: text(device), guid: [guid; 16], channels: 2, master: Level::FULL, mute: false }
    }

    fn open(t: &mut Sessions, a: &Asker, device: &str, guid: u8) -> Result<u64, Error> {
        t.open(a, &wanted(device, guid), a.who.process as u32 * 4, text("a.exe"), [9; 16])
    }

    fn play(t: &mut Sessions, process: u64, session: u64, number: u64, device: u32) -> Result<(), Error> {
        t.add_stream(process, number, device)?;
        if session == 0 { Ok(()) } else { t.join(process, number, session) }
    }

    fn level(v: f32) -> Level {
        Level::new(v).unwrap()
    }

    fn listed(t: &Sessions, a: &Asker, device: &str) -> Vec<u64> {
        let mut out = [0; SESSIONS];
        let n = t.list(a, &text(device), 0, &mut out);
        out[..n].to_vec()
    }

    #[test]
    fn values() {
        for v in [-0.1, 1.1, f32::NAN, f32::INFINITY] {
            assert_eq!(Level::new(v), None, "{v}");
        }
        assert_eq!(Text::<3>::new(&[1, 2, 3, 0, 4]).unwrap().get(), [1, 2, 3], "a zero ends it");
        assert_eq!(Text::<3>::new(&[1, 2, 3, 4]), None, "nothing is cut off");
        let mut t = Box::new(Sessions::new());
        let a = asker(1, b"u", 1, true);
        assert_eq!(open(&mut t, &a, "", 1), Err(Error::Value));
        assert_eq!(t.open(&a, &Wanted { channels: 9, ..wanted("d", 1) }, 4, Path::EMPTY, [0; 16]), Err(Error::Value));
        let n = open(&mut t, &a, "d", 1).unwrap();
        assert_eq!(t.change(&a, n, &Change::Channel(2, level(0.5)), [0; 16]), Err(Error::Value));
        assert_eq!(t.change(&a, n, &Change::Channel(usize::MAX, level(0.5)), [0; 16]), Err(Error::Value));
    }

    #[test]
    fn one_for_each_program_device_and_guid() {
        let mut t = Box::new(Sessions::new());
        let (a, b) = (asker(1, b"u", 1, true), asker(2, b"u", 1, true));
        let first = open(&mut t, &a, "d", 1).unwrap();
        assert_eq!(open(&mut t, &a, "d", 1), Ok(first));
        let rest = [open(&mut t, &a, "d", 2), open(&mut t, &a, "e", 1), open(&mut t, &b, "d", 1)].map(Result::unwrap);
        assert!(!rest.contains(&first));
        assert_eq!(listed(&t, &a, "d"), [first, rest[0], rest[2]]);
        let mut one = [0];
        assert_eq!((t.list(&a, &text("d"), first, &mut one), one), (1, [rest[0]]), "goes on where it was");
        // a wider stream makes the session wider, a smaller one changes nothing
        let version = t.read(&a, first).unwrap().version;
        t.open(&a, &Wanted { channels: 6, ..wanted("d", 1) }, 4, Path::EMPTY, [0; 16]).unwrap();
        open(&mut t, &a, "d", 1).unwrap();
        let s = t.read(&a, first).unwrap();
        assert_eq!((s.channels, s.version, s.group), (6, version + 1, [9; 16]));
    }

    #[test]
    fn who_may_see_and_change() {
        let mut t = Box::new(Sessions::new());
        let owner = asker(1, b"u", 1, false);
        let n = open(&mut t, &owner, "d", 1).unwrap();
        let volume = Change::Master(level(0.5));
        for (a, why) in [
            (asker(2, b"u", 1, false), "may only play"),
            (asker(4, b"u", 2, true), "another Windows session"),
        ] {
            assert_eq!(t.read(&a, n).err(), Some(Error::Unknown), "{why}");
            assert_eq!(t.change(&a, n, &volume, [0; 16]), Err(Error::Unknown), "{why}");
            assert!(listed(&t, &a, "d").is_empty(), "{why}");
            assert_eq!(t.read(&a, 77).err(), Some(Error::Unknown), "same answer as for one that is not there");
            assert_eq!(play(&mut t, a.who.process, n, 1, 1), Err(Error::Unknown));
        }
        assert!(t.read(&asker(3, b"v", 1, true), n).is_ok(), "another user in the same Windows session");
        let mixer = asker(5, b"u", 1, true);
        assert_eq!(t.change(&mixer, n, &volume, [0; 16]), Ok(true));
        assert_eq!(t.change(&mixer, n, &volume, [0; 16]), Ok(true), "a volume counts every time");
        assert_eq!(t.read(&owner, n).unwrap().master, level(0.5));
        assert_eq!(t.change(&mixer, n, &Change::Name(text("x")), [0; 16]), Err(Error::Unknown), "the name is the program's own");
        assert_eq!(t.change(&owner, n, &Change::Name(text("x")), [0; 16]), Ok(true));
        assert_eq!(play(&mut t, 5, n, 1, 1), Err(Error::Unknown), "nobody plays in the session of another program");
    }

    #[test]
    fn volumes() {
        let mut t = Box::new(Sessions::new());
        let a = asker(1, b"u", 1, true);
        let n = t.open(&a, &Wanted { master: level(0.5), ..wanted("d", 1) }, 4, Path::EMPTY, [0; 16]).unwrap();
        t.change(&a, n, &Change::Channel(1, level(0.5)), [0; 16]).unwrap();
        assert_eq!(t.read(&a, n).unwrap().factors(), [0.5, 0.25, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5]);
        t.change(&a, n, &Change::Channels([level(0.0); CHANNELS]), [0; 16]).unwrap();
        assert_eq!(t.read(&a, n).unwrap().factors(), [0.0, 0.0, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5], "only its two channels");
        t.change(&a, n, &Change::Mute(true), [0; 16]).unwrap();
        assert_eq!(t.read(&a, n).unwrap().factors(), [0.0; CHANNELS]);
        assert_eq!(t.read(&a, n).unwrap().master, level(0.5), "mute keeps the volume");
    }

    #[test]
    fn icons() {
        for (path, bad) in [("C:\\a.ico", false), ("%SystemRoot%\\a.dll,-1", false), ("@a.dll,-1", false), ("\\a.ico", false), ("", false), ("/", false),
            ("\\\\pc\\a.ico", true), ("//pc/a", true), ("\\/pc", true), ("@\"\\\\pc\\a", true), (" \\\\?\\UNC\\pc", true), ("\\??\\UNC\\pc", true)] {
            assert_eq!(is_on_network(text::<260>(path).get()), bad, "{path}");
        }
    }

    #[test]
    fn states() {
        let mut t = Box::new(Sessions::new());
        let a = asker(1, b"u", 1, true);
        let n = open(&mut t, &a, "d", 1).unwrap();
        let look = |t: &Sessions| (t.read(&a, n).unwrap().state(), t.read(&a, n).unwrap().version);
        assert_eq!(look(&t), (State::Inactive, 1), "without a stream");
        play(&mut t, 1, n, 10, 7).unwrap();
        play(&mut t, 1, n, 11, 7).unwrap();
        assert_eq!(play(&mut t, 1, n, 12, 8), Err(Error::Value), "one device for all its streams");
        assert_eq!(look(&t), (State::Inactive, 1));
        t.runs(1, 10, true);
        t.runs(1, 10, true);
        t.runs(1, 11, true);
        t.runs(1, 10, false);
        assert_eq!(look(&t), (State::Active, 2), "one still plays");
        t.runs(2, 11, false);
        assert_eq!(look(&t), (State::Active, 2), "another program changes nothing");
        t.runs(1, 11, false);
        t.remove_stream(1, 10);
        t.remove_stream(1, 10);
        assert_eq!(look(&t), (State::Inactive, 3));
        t.remove_stream(1, 11);
        assert_eq!(look(&t), (State::Inactive, 3));
        play(&mut t, 1, n, 13, 7).unwrap();
        assert_eq!(look(&t), (State::Inactive, 3), "used again");
        t.runs(1, 13, true);
        t.remove_stream(1, 13);
        assert_eq!(look(&t), (State::Inactive, 5), "one that goes while it plays");
        // records, or plays alone
        assert_eq!(t.change(&a, n, &Change::Elsewhere(true), [0; 16]), Ok(true));
        assert_eq!(look(&t), (State::Active, 6));
        play(&mut t, 1, n, 14, 7).unwrap();
        t.runs(1, 14, true);
        assert_eq!(t.change(&a, n, &Change::Elsewhere(false), [0; 16]), Ok(false), "the other one still plays");
        assert_eq!(t.change(&asker(2, b"u", 1, true), n, &Change::Elsewhere(true), [0; 16]), Err(Error::Unknown));
        t.look(|process, number| (process, number) != (1, 14));
        assert_eq!(look(&t), (State::Inactive, 7), "its device is gone");
    }

    #[test]
    fn what_the_engine_gets() {
        let mut t = Box::new(Sessions::new());
        let a = asker(1, b"u", 1, true);
        let (n, other) = (open(&mut t, &a, "d", 1).unwrap(), open(&mut t, &a, "d", 2).unwrap());
        for (session, stream) in [(n, 10), (n, 11), (other, 12), (0, 13)] {
            play(&mut t, 1, session, stream, 7).unwrap();
        }
        let sent = |t: &mut Sessions| {
            let (mut all, mut after) = (Vec::new(), 0);
            while let Some((process, stream)) = t.waiting(after) {
                all.push((stream, t.to_send(process, stream).unwrap()[..2].to_vec()));
                after = stream;
            }
            all
        };
        assert_eq!(sent(&mut t).len(), 4, "a new stream has to get its volumes");
        assert!(sent(&mut t).is_empty());
        t.change(&a, n, &Change::Master(level(0.5)), [0; 16]).unwrap();
        assert_eq!(sent(&mut t), [(10, [0.5; 2].to_vec()), (11, [0.5; 2].to_vec())], "only streams of this session");
        t.volumes(1, 10, [level(0.5); CHANNELS]).unwrap();
        t.volumes(1, 13, [level(0.5); CHANNELS]).unwrap();
        assert_eq!(sent(&mut t), [(10, [0.25; 2].to_vec()), (13, [0.5; 2].to_vec())]);
        assert_eq!(t.volumes(2, 10, [level(0.0); CHANNELS]), Err(Error::Unknown));
        t.change(&a, n, &Change::Name(text("x")), [0; 16]).unwrap();
        assert!(sent(&mut t).is_empty(), "a name is not heard");
        t.change(&a, n, &Change::Mute(true), [0; 16]).unwrap();
        assert_eq!(t.to_send(1, 11), Some([0.0; CHANNELS]));
        t.not_sent(1, 11);
        assert_eq!(sent(&mut t).len(), 2, "what failed is sent again");
        t.end_of(1);
        assert_eq!(t.waiting(0), None);
    }

    #[test]
    fn meters() {
        let mut t = Sessions::new();
        let (a, other, boxed) = (asker(1, b"u", 1, true), asker(2, b"v", 1, true), asker(3, b"u", 1, false));
        let n = open(&mut t, &a, "d", 1).unwrap();
        let of = |n: u64| Some(if n == 10 { [0.5, 0.1, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0] } else { [0.2, 1.5, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0] });
        play(&mut t, 1, n, 10, 7).unwrap();
        play(&mut t, 1, n, 11, 7).unwrap();
        t.runs(1, 10, true);
        t.runs(1, 11, true);
        let d = Device::new(&"d".encode_utf16().collect::<Vec<_>>()).unwrap();
        assert!(t.levels(&a, n, of).unwrap().1[..2] == [0.5, 1.5] && t.plays_on(&d).is_some());
        assert_eq!(t.levels(&other, n, of).unwrap().1[1], 1.5);
        assert!(t.levels(&boxed, n, of).is_err());
        t.runs(1, 11, false);
        assert_eq!(t.levels(&a, n, of).unwrap().1[..2], [0.5, 0.1]);
        t.runs(1, 10, false);
        assert!(t.levels(&a, n, of).unwrap().1 == [0.0; CHANNELS] && t.plays_on(&d).is_none());
    }

    #[test]
    fn limits_and_end() {
        let mut t = Box::new(Sessions::new());
        let a = asker(1, b"u", 1, true);
        let n = (0..=255).filter(|g| open(&mut t, &a, "d", *g).is_ok()).count();
        assert_eq!(n, 32, "one program");
        assert_eq!(open(&mut t, &a, "d", 255), Err(Error::Full));
        assert!(open(&mut t, &a, "d", 0).is_ok(), "one that is there is always found");
        let other = open(&mut t, &asker(2, b"u", 1, true), "d", 1).unwrap();
        t.end_of(1);
        assert_eq!(listed(&t, &a, "d"), [other]);
        let new = open(&mut t, &a, "d", 1).unwrap();
        assert!(new > other, "a number never comes back");
    }

    #[test]
    fn notices() {
        let mut t = Box::new(Sessions::new());
        let (a, b, boxed) = (asker(1, b"u", 1, true), asker(2, b"v", 1, true), asker(3, b"u", 1, false));
        let n = open(&mut t, &a, "d", 1).unwrap();
        let news = t.news().unwrap();
        assert!(news.is_for(&a) && news.is_for(&b) && !news.is_for(&boxed) && !news.is_for(&asker(4, b"u", 2, true)), "a new session");
        assert_eq!(t.news(), None, "told once");

        let mut set = |c: Change, g: u8| t.change(&b, n, &c, [g; 16]).unwrap();
        assert!(set(Change::Master(level(0.5)), 1) && set(Change::Mute(true), 1));
        assert!(!set(Change::Mute(true), 2), "nothing new");
        let s = *t.read(&a, n).unwrap();
        assert_eq!((s.version, s.context, s.context_from, s.volumes), (3, [1; 16], 2, 2), "both changes had it");
        assert!(t.news().is_some() && t.news().is_none(), "several changes are one notice");

        t.change(&a, n, &Change::Name(text("x")), [2; 16]).unwrap();
        t.change(&a, n, &Change::Name(text("x")), [3; 16]).unwrap();
        t.change(&a, n, &Change::Elsewhere(true), [4; 16]).unwrap();
        let s = *t.read(&a, n).unwrap();
        assert_eq!((s.version, s.context, s.context_from, s.names, s.icons), (5, [2; 16], 4, 1, 0), "the state has no context");
        assert!(t.news().is_some());

        assert_eq!(t.end_of(9), None);
        assert!(t.end_of(1).is_some_and(|n| n.is_for(&b)) && t.news().is_none());
    }
}
