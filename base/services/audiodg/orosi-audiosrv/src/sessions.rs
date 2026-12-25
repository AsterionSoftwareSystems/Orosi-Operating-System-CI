// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Sessions: the streams of a program that share a volume
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! A session is one row in the volume mixer. It belongs to one program and one device. Programs of the same user in the same
//! Windows session may see it and change its volume. For everybody else it does not exist: a number that is wrong and one
//! that is forbidden get the same answer.

use crate::limits::{Limits, Use, Who, SESSIONS, SESSION_SHARES, USER_BYTES};

pub const CHANNELS: usize = 8;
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
    Expired,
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
    process: u64,
    user: [u8; USER_BYTES],
    user_bytes: usize,
    windows_session: u32,
    streams: u32,
    running: u32,
    had_streams: bool,
}

impl Session {
    pub const fn state(&self) -> State {
        if self.running > 0 {
            State::Active
        } else if self.had_streams && self.streams == 0 {
            State::Expired
        } else {
            State::Inactive
        }
    }

    /// What the engine multiplies each channel with. Windows 11 squares both volumes.
    pub fn factors(&self) -> [f32; CHANNELS] {
        let all = if self.mute { 0.0 } else { self.master.get() * self.master.get() };
        self.levels.map(|l| all * l.get() * l.get())
    }

    fn is_for(&self, a: &Asker) -> bool {
        self.process == a.who.process
            || a.others && self.windows_session == a.windows_session && self.user.get(..self.user_bytes) == Some(a.who.user)
    }
}

pub struct Sessions {
    places: [Option<Session>; SESSIONS],
    limits: Limits<SESSIONS>,
    last: u64,
}

impl Sessions {
    pub const fn new() -> Self {
        Self { places: [const { None }; SESSIONS], limits: Limits::new(&SESSION_SHARES), last: 0 }
    }

    /// The program's session with this GUID on this device, a new one if there is none. `process_id`, `path` and `group` are
    /// what the service knows, not what the program says.
    pub fn open(&mut self, a: &Asker, w: &Wanted, process_id: u32, path: Path, group: Guid) -> Result<u64, Error> {
        if w.channels > CHANNELS || w.device.get().is_empty() {
            return Err(Error::Value);
        }
        if let Some(s) = self.places.iter_mut().flatten().find(|s| s.process == a.who.process && s.guid == w.guid && s.device == w.device) {
            if s.channels < w.channels {
                s.channels = w.channels;
                s.version = s.version.wrapping_add(1);
            }
            return Ok(s.number);
        }
        let place = self.places.iter_mut().find(|p| p.is_none()).ok_or(Error::Full)?;
        let mut user = [0; USER_BYTES];
        user.get_mut(..a.who.user.len()).ok_or(Error::Value)?.copy_from_slice(a.who.user);
        let number = self.last.checked_add(1).ok_or(Error::Full)?;
        self.limits.take(number, a.who, Use::default()).map_err(|_| Error::Full)?;
        self.last = number;
        *place = Some(Session {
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
            process: a.who.process,
            user,
            user_bytes: a.who.user.len(),
            windows_session: a.windows_session,
            streams: 0,
            running: 0,
            had_streams: false,
        });
        Ok(number)
    }

    pub fn read(&self, a: &Asker, number: u64) -> Result<&Session, Error> {
        self.places.iter().flatten().find(|s| s.number == number && s.is_for(a)).ok_or(Error::Unknown)
    }

    /// The numbers after `after`, in order. Fewer than `out` holds: that was all.
    pub fn list(&self, a: &Asker, device: &Device, after: u64, out: &mut [u64]) -> usize {
        let (mut n, mut after) = (0usize, after);
        for o in out {
            let next = self.places.iter().flatten().filter(|s| s.number > after && s.device == *device && s.is_for(a)).map(|s| s.number).min();
            let Some(next) = next else { break };
            *o = next;
            after = next;
            n = n.saturating_add(1);
        }
        n
    }

    /// Says whether something is different now. Name, icon and group are only for the program itself.
    pub fn change(&mut self, a: &Asker, number: u64, change: &Change) -> Result<bool, Error> {
        let s = self.places.iter_mut().flatten().find(|s| s.number == number && s.is_for(a)).ok_or(Error::Unknown)?;
        let own = s.process == a.who.process;
        let before = *s;
        match *change {
            Change::Master(l) => s.master = l,
            Change::Mute(m) => s.mute = m,
            Change::Channel(n, l) => {
                let channels = s.channels;
                *s.levels.get_mut(n).filter(|_| n < channels).ok_or(Error::Value)? = l;
            }
            Change::Channels(all) => {
                for (to, from) in s.levels.iter_mut().zip(all).take(s.channels) {
                    *to = from;
                }
            }
            Change::Name(t) if own => s.name = t,
            Change::Icon(t) if own => s.icon = t,
            Change::Group(g) if own => s.group = g,
            Change::Name(_) | Change::Icon(_) | Change::Group(_) => return Err(Error::Unknown),
        }
        let changed = *s != before;
        if changed {
            s.version = s.version.wrapping_add(1);
        }
        Ok(changed)
    }

    /// A stream of this program joins the session.
    pub fn add_stream(&mut self, process: u64, number: u64) -> Result<(), Error> {
        self.of(process, number, |s| {
            s.streams = s.streams.saturating_add(1);
            s.had_streams = true;
        })
    }

    /// It leaves. It must have been stopped with `runs` first.
    pub fn remove_stream(&mut self, process: u64, number: u64) -> Result<(), Error> {
        self.of(process, number, |s| s.streams = s.streams.saturating_sub(1))
    }

    /// One stream of the session starts or stops.
    pub fn runs(&mut self, process: u64, number: u64, starts: bool) -> Result<(), Error> {
        self.of(process, number, |s| s.running = if starts { s.running.saturating_add(1) } else { s.running.saturating_sub(1) })
    }

    /// The program has ended.
    pub fn end_of(&mut self, process: u64) {
        for p in &mut self.places {
            if let Some(s) = p.take_if(|s| s.process == process) {
                self.limits.give_back(s.number);
            }
        }
    }

    fn of(&mut self, process: u64, number: u64, f: impl FnOnce(&mut Session)) -> Result<(), Error> {
        let s = self.places.iter_mut().flatten().find(|s| s.number == number && s.process == process).ok_or(Error::Unknown)?;
        let before = s.state();
        f(s);
        if s.state() != before {
            s.version = s.version.wrapping_add(1);
        }
        Ok(())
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
        assert_eq!(t.change(&a, n, &Change::Channel(2, level(0.5))), Err(Error::Value));
        assert_eq!(t.change(&a, n, &Change::Channel(usize::MAX, level(0.5))), Err(Error::Value));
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
            (asker(3, b"v", 1, true), "another user"),
            (asker(4, b"u", 2, true), "another Windows session"),
        ] {
            assert_eq!(t.read(&a, n).err(), Some(Error::Unknown), "{why}");
            assert_eq!(t.change(&a, n, &volume), Err(Error::Unknown), "{why}");
            assert!(listed(&t, &a, "d").is_empty(), "{why}");
            assert_eq!(t.read(&a, 77).err(), Some(Error::Unknown), "same answer as for one that is not there");
            assert_eq!(t.add_stream(a.who.process, n), Err(Error::Unknown));
        }
        let mixer = asker(5, b"u", 1, true);
        assert_eq!(t.change(&mixer, n, &volume), Ok(true));
        assert_eq!(t.change(&mixer, n, &volume), Ok(false), "nothing new");
        assert_eq!(t.read(&owner, n).unwrap().master, level(0.5));
        assert_eq!(t.change(&mixer, n, &Change::Name(text("x"))), Err(Error::Unknown), "the name is the program's own");
        assert_eq!(t.change(&owner, n, &Change::Name(text("x"))), Ok(true));
        assert_eq!(t.add_stream(5, n), Err(Error::Unknown), "nobody plays in the session of another program");
    }

    #[test]
    fn volumes() {
        let mut t = Box::new(Sessions::new());
        let a = asker(1, b"u", 1, true);
        let n = t.open(&a, &Wanted { master: level(0.5), ..wanted("d", 1) }, 4, Path::EMPTY, [0; 16]).unwrap();
        t.change(&a, n, &Change::Channel(1, level(0.5))).unwrap();
        assert_eq!(t.read(&a, n).unwrap().factors(), [0.25, 0.0625, 0.25, 0.25, 0.25, 0.25, 0.25, 0.25]);
        t.change(&a, n, &Change::Channels([level(0.0); CHANNELS])).unwrap();
        assert_eq!(t.read(&a, n).unwrap().factors(), [0.0, 0.0, 0.25, 0.25, 0.25, 0.25, 0.25, 0.25], "only its two channels");
        t.change(&a, n, &Change::Mute(true)).unwrap();
        assert_eq!(t.read(&a, n).unwrap().factors(), [0.0; CHANNELS]);
        assert_eq!(t.read(&a, n).unwrap().master, level(0.5), "mute keeps the volume");
    }

    #[test]
    fn states() {
        let mut t = Box::new(Sessions::new());
        let a = asker(1, b"u", 1, true);
        let n = open(&mut t, &a, "d", 1).unwrap();
        let look = |t: &Sessions| (t.read(&a, n).unwrap().state(), t.read(&a, n).unwrap().version);
        assert_eq!(look(&t), (State::Inactive, 1), "without a stream");
        t.add_stream(1, n).unwrap();
        t.add_stream(1, n).unwrap();
        assert_eq!(look(&t), (State::Inactive, 1));
        t.runs(1, n, true).unwrap();
        t.runs(1, n, true).unwrap();
        t.runs(1, n, false).unwrap();
        assert_eq!(look(&t), (State::Active, 2), "one still plays");
        t.runs(1, n, false).unwrap();
        t.remove_stream(1, n).unwrap();
        assert_eq!(look(&t), (State::Inactive, 3));
        t.remove_stream(1, n).unwrap();
        t.remove_stream(1, n).unwrap();
        assert_eq!(look(&t), (State::Expired, 4));
        t.add_stream(1, n).unwrap();
        assert_eq!(look(&t), (State::Inactive, 5), "used again");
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
}
