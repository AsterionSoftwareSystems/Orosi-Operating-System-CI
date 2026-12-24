// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Programs that are connected
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! A program can have several connections. It is one entry, and its streams are closed when the last connection is gone or
//! the process has ended, whichever comes first.

use crate::limits::Who;

/// More than one entry for each connection cannot happen, and rpcrt4 limits the connections.
pub const PROGRAMS: usize = 512;
const MOST_CONNECTIONS: u32 = 64;

struct Entry<P> {
    number: u64,
    process_id: u32,
    connections: u32,
    /// Taken out of use; the hub still has to close its streams.
    gone: bool,
    program: P,
}

pub trait Program {
    fn user(&self) -> &[u8];
    fn weak(&self) -> bool;
    /// One more connection of the same process. Its rights can only shrink.
    fn also(&mut self, other: Self);
    fn has_ended(&self) -> bool;
}

pub struct Programs<P> {
    entries: [Option<Entry<P>>; PROGRAMS],
    last: u64,
}

impl<P: Program> Programs<P> {
    pub const fn new() -> Self {
        Self { entries: [const { None }; PROGRAMS], last: 0 }
    }

    /// Returns the number that stands for the program. `None`: another user has the same process, or the table is full.
    pub fn connect(&mut self, process_id: u32, program: P) -> Option<u64> {
        // the entry keeps the process open, so its id cannot belong to a new process
        if let Some(e) = self.entries.iter_mut().flatten().find(|e| e.process_id == process_id && !e.gone) {
            if e.program.user() != program.user() || e.connections >= MOST_CONNECTIONS {
                return None;
            }
            e.connections = e.connections.saturating_add(1);
            e.program.also(program);
            return Some(e.number);
        }
        let place = self.entries.iter_mut().find(|e| e.is_none())?;
        self.last = self.last.checked_add(1)?;
        *place = Some(Entry { number: self.last, process_id, connections: 1, gone: false, program });
        Some(self.last)
    }

    pub fn disconnect(&mut self, number: u64) {
        if let Some(e) = self.entries.iter_mut().flatten().find(|e| e.number == number) {
            e.connections = e.connections.saturating_sub(1);
            e.gone |= e.connections == 0;
        }
    }

    pub fn with<T>(&self, number: u64, f: impl FnOnce(&P, Who) -> T) -> Option<T> {
        let e = self.entries.iter().flatten().find(|e| e.number == number && !e.gone)?;
        Some(f(&e.program, Who { process: number, user: e.program.user(), weak: e.program.weak() }))
    }

    /// Looks for ended processes and hands out one program that is gone. The caller closes its streams first and then
    /// calls `remove`.
    pub fn next_gone(&mut self) -> Option<u64> {
        self.entries.iter().flatten().find(|e| e.gone).map(|e| e.number)
    }

    /// Looks at one of `parts` parts of the table.
    pub fn look(&mut self, part: usize, parts: usize) {
        for e in self.entries.iter_mut().skip(part).step_by(parts.max(1)).flatten() {
            e.gone |= e.program.has_ended();
        }
    }

    pub fn remove(&mut self, number: u64) -> Option<P> {
        self.entries.iter_mut().find(|e| e.as_ref().is_some_and(|e| e.number == number && e.gone))?.take().map(|e| e.program)
    }
}

impl<P: Program> Default for Programs<P> {
    fn default() -> Self {
        Self::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[derive(Clone)]
    struct Fake(&'static [u8], bool, bool);
    impl Program for Fake {
        fn user(&self) -> &[u8] {
            self.0
        }
        fn weak(&self) -> bool {
            self.1
        }
        fn also(&mut self, other: Self) {
            self.1 |= other.1;
        }
        fn has_ended(&self) -> bool {
            self.2
        }
    }

    #[test]
    fn connections_of_one_program() {
        let mut p = Programs::new();
        let a = p.connect(10, Fake(b"a", false, false)).unwrap();
        assert_eq!(p.with(a, |_, w| w.weak), Some(false));
        assert_eq!(p.connect(10, Fake(b"a", true, false)), Some(a));
        assert_eq!(p.with(a, |_, w| w.weak), Some(true), "the weaker one counts");
        assert_eq!(p.connect(10, Fake(b"b", false, false)), None);
        assert_ne!(p.connect(11, Fake(b"a", false, false)), Some(a));
        p.disconnect(a);
        assert_eq!(p.next_gone(), None);
        p.disconnect(a);
        assert_eq!(p.next_gone(), Some(a));
        assert!(p.with(a, |_, _| ()).is_none());
        let again = p.connect(10, Fake(b"a", false, false)).unwrap();
        assert_ne!(again, a, "a new entry, because the old streams are still being closed");
        assert!(p.remove(a).is_some() && p.remove(a).is_none() && p.remove(again).is_none());
        assert_eq!(p.next_gone(), None);
        p.disconnect(12345);
    }

    #[test]
    fn ended_processes() {
        let mut p = Programs::new();
        let n: std::vec::Vec<_> = (0..20).map(|i| p.connect(i, Fake(b"a", false, i == 13)).unwrap()).collect();
        for part in 0..10 {
            p.look(part, 10);
        }
        assert_eq!(p.next_gone(), Some(n[13]));
    }

    #[test]
    fn full() {
        let mut p = Programs::new();
        assert_eq!((0..).take_while(|i| p.connect(*i, Fake(b"a", false, false)).is_some()).count(), PROGRAMS);
        let mut p = Programs::new();
        assert_eq!((0..).take_while(|_| p.connect(1, Fake(b"a", false, false)).is_some()).count(), 64);
    }
}
