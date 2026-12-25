// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     What has changed between two looks at a session
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Several changes between two looks give one notice of each kind, with the last values. Windows 11 gives one for each change.

pub type Guid = [u8; 16];
const CHANNELS: usize = 8;
/// More than one channel, or it is not known which.
pub const SEVERAL: u32 = u32::MAX;

/// What a program has been told about a session.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct View {
    pub version: u64,
    pub state: u32,
    pub channels: u32,
    pub volume: f32,
    pub mute: bool,
    pub levels: [f32; CHANNELS],
    pub group: Guid,
    pub names: u32,
    pub icons: u32,
    pub volumes: u32,
    pub level_sets: u32,
    pub level_set: u32,
    pub context: Guid,
    /// from this version on, all changes had this context
    pub context_from: u64,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Notice {
    Volume,
    /// the channel
    Level(u32),
    Name,
    Icon,
    Group,
    State,
}

/// What to tell a program that knows `old`. The second value goes with all but the state: the context of the changes if all
/// had the same one, otherwise zeros. A program could take a foreign change for its own.
pub fn differences(old: &View, new: &View) -> ([Option<Notice>; 6], Guid) {
    let level = if new.level_sets == old.level_sets.wrapping_add(1) { new.level_set } else { SEVERAL };
    let all = [
        (new.volumes != old.volumes).then_some(Notice::Volume),
        (new.level_sets != old.level_sets).then_some(Notice::Level(level)),
        (new.names != old.names).then_some(Notice::Name),
        (new.icons != old.icons).then_some(Notice::Icon),
        (new.group != old.group).then_some(Notice::Group),
        (new.state != old.state).then_some(Notice::State),
    ];
    let one = new.context_from <= old.version.saturating_add(1);
    (all, if one { new.context } else { [0; 16] })
}

#[cfg(test)]
mod tests {
    use super::*;

    fn told(old: &View, new: &View) -> std::vec::Vec<Notice> {
        differences(old, new).0.into_iter().flatten().collect()
    }

    #[test]
    fn kinds() {
        let v = View { version: 5, names: u32::MAX, ..View::default() };
        assert!(told(&v, &View { version: 6, ..v }).is_empty());
        assert_eq!(told(&v, &View { volumes: 1, ..v }), [Notice::Volume], "also with the same volume");
        assert_eq!(told(&v, &View { names: 0, state: 1, ..v }), [Notice::Name, Notice::State]);
        assert_eq!(told(&v, &View { icons: 1, group: [1; 16], ..v }), [Notice::Icon, Notice::Group]);
        assert_eq!(told(&v, &View { level_sets: 1, level_set: 3, ..v }), [Notice::Level(3)]);
        assert_eq!(told(&v, &View { level_sets: 2, level_set: 3, ..v }), [Notice::Level(SEVERAL)]);
    }

    #[test]
    fn contexts() {
        let old = View { version: 5, ..View::default() };
        let new = |from| View { version: 8, context: [7; 16], context_from: from, ..old };
        assert_eq!(differences(&old, &new(3)).1, [7; 16]);
        assert_eq!(differences(&old, &new(6)).1, [7; 16]);
        assert_eq!(differences(&old, &new(7)).1, [0; 16], "version 6 had another one");
    }
}
