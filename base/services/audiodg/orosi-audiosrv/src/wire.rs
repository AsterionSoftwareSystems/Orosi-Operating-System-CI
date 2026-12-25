// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Sessions as they travel between programs and the service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! The structures of orosiaudio.idl, and the checks of what a program sends.

use crate::sessions::{Change, Device, Error, Guid, Level, Session, State, Text, Wanted, CHANNELS};

pub const LONGEST: usize = 260;
/// Numbers in one answer to `AudioSessionList`.
pub const NUMBERS: usize = 32;

/// `AUDIO_SESSION_OPEN`.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct OpenSession {
    pub device: [u16; 64],
    pub guid: Guid,
    pub channels: u32,
    pub master: u32,
    pub mute: u32,
}

/// `AUDIO_SESSION`.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct SessionReply {
    pub version: u64,
    pub process_id: u32,
    pub state: u32,
    pub channels: u32,
    pub master: u32,
    pub mute: u32,
    pub levels: [u32; CHANNELS],
    pub guid: Guid,
    pub group: Guid,
    pub same_user: u32,
    pub names: u32,
    pub icons: u32,
    pub volumes: u32,
    pub level_sets: u32,
    pub context: Guid,
    pub level_set: u32,
    pub reserved: u32,
    pub context_from: u64,
}

const _: () = assert!(size_of::<OpenSession>() == 156 && size_of::<SessionReply>() == 144);

/// A text without its zero may have been cut off.
fn text<const N: usize>(units: &[u16]) -> Result<Text<N>, Error> {
    let end = units.iter().position(|u| *u == 0).filter(|n| *n < N).ok_or(Error::Value)?;
    units.get(..end).and_then(Text::new).ok_or(Error::Value)
}

fn level(bits: u32) -> Result<Level, Error> {
    Level::new(f32::from_bits(bits)).ok_or(Error::Value)
}

impl OpenSession {
    pub fn parse(&self) -> Result<Wanted, Error> {
        let device: Device = text(&self.device)?;
        Ok(Wanted { device, guid: self.guid, channels: self.channels as usize, master: level(self.master)?, mute: self.mute != 0 })
    }
}

impl From<&Session> for SessionReply {
    fn from(s: &Session) -> Self {
        let state = match s.state() {
            State::Inactive => 0,
            State::Active => 1,
        };
        Self {
            version: s.version,
            process_id: s.process_id,
            state,
            channels: s.channels as u32,
            master: s.master.get().to_bits(),
            mute: u32::from(s.mute),
            levels: s.levels.map(|l| l.get().to_bits()),
            guid: s.guid,
            group: s.group,
            same_user: 0,
            names: s.names,
            icons: s.icons,
            volumes: s.volumes,
            level_sets: s.level_sets,
            level_set: s.level_set,
            context: s.context,
            reserved: 0,
            context_from: s.context_from,
        }
    }
}

/// `AudioSessionChange`.
pub fn change(kind: u32, index: u32, values: &[u32; CHANNELS]) -> Result<Change, Error> {
    let [first, ..] = *values;
    Ok(match kind {
        1 => Change::Master(level(first)?),
        2 => Change::Mute(first != 0),
        3 => Change::Channel(index as usize, level(first)?),
        4 => {
            let mut all = [Level::FULL; CHANNELS];
            for (to, from) in all.iter_mut().zip(values) {
                *to = level(*from)?;
            }
            Change::Channels(all)
        }
        5 => {
            let mut group = [0; 16];
            for (to, from) in group.chunks_exact_mut(4).zip(values) {
                to.copy_from_slice(&from.to_le_bytes());
            }
            Change::Group(group)
        }
        6 => Change::Elsewhere(first != 0),
        _ => return Err(Error::Value),
    })
}

/// `AudioSessionSetText`.
pub fn text_change(kind: u32, units: &[u16; LONGEST]) -> Result<Change, Error> {
    match kind {
        2 => text(units).map(Change::Name),
        3 => text(units).map(Change::Icon),
        _ => Err(Error::Value),
    }
}

/// `AudioSessionText`: 1 path of the program, 2 name, 3 icon, 4 device.
pub fn read_text(s: &Session, kind: u32) -> Result<[u16; LONGEST], Error> {
    let from = match kind {
        1 => s.path.get(),
        2 => s.name.get(),
        3 => s.icon.get(),
        4 => s.device.get(),
        _ => return Err(Error::Value),
    };
    let mut units = [0; LONGEST];
    units.iter_mut().zip(from).for_each(|(to, u)| *to = *u);
    Ok(units)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn units<const N: usize>(s: &str) -> [u16; N] {
        let mut u = [0; N];
        u.iter_mut().zip(s.encode_utf16()).for_each(|(to, c)| *to = c);
        u
    }

    #[test]
    fn what_a_program_says() {
        let good = OpenSession { device: units("d"), guid: [1; 16], channels: 2, master: 0.5f32.to_bits(), mute: 7 };
        let w = good.parse().unwrap();
        assert_eq!((w.device.get(), w.guid, w.channels, w.master.get(), w.mute), (&units::<1>("d")[..], [1; 16], 2, 0.5, true));
        assert!(OpenSession { device: [65; 64], ..good }.parse().is_err(), "no zero");
        for bad in [f32::NAN, -0.5, 1.5] {
            assert!(OpenSession { master: bad.to_bits(), ..good }.parse().is_err());
        }
    }

    #[test]
    fn changes() {
        let (half, one) = (0.5f32.to_bits(), 1f32.to_bits());
        let l = |v| Level::new(v).unwrap();
        let v = [half, one, one, one, one, one, one, one];
        assert_eq!(change(1, 9, &v), Ok(Change::Master(l(0.5))));
        assert_eq!(change(2, 0, &[0; 8]), Ok(Change::Mute(false)));
        assert_eq!(change(3, 1, &v), Ok(Change::Channel(1, l(0.5))));
        assert_eq!(change(4, 0, &[half; 8]), Ok(Change::Channels([l(0.5); 8])));
        assert_eq!(change(4, 0, &[one, one, one, one, one, one, one, u32::MAX]), Err(Error::Value));
        assert_eq!(change(5, 0, &[0x0403_0201, 0, 0, 0x100F_0E0D, 9, 9, 9, 9]), Ok(Change::Group([1, 2, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0, 13, 14, 15, 16])));
        assert_eq!(change(6, 0, &v), Ok(Change::Elsewhere(true)));
        assert_eq!(change(7, 0, &v), Err(Error::Value));
    }

    #[test]
    fn texts() {
        assert_eq!(text_change(2, &units("name")), Ok(Change::Name(Text::new(&units::<4>("name")).unwrap())));
        assert!(text_change(3, &units("C:\\a.ico")).is_ok());
        assert_eq!(text_change(1, &units("x")), Err(Error::Value), "the path is known to the service");
        assert_eq!(text_change(3, &[65; LONGEST]), Err(Error::Value), "no zero");
        let mut long = [65; LONGEST];
        long[127] = 0;
        assert!(text_change(2, &long).is_ok());
        long[127] = 65;
        long[128] = 0;
        assert_eq!(text_change(2, &long), Err(Error::Value), "a name has room for 127 and its zero");
    }
}
