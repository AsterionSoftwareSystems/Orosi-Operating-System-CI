// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     One order at a time for a thread that may take too long
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! The hub asks, the endpoint thread works. If the hub does not want to wait any longer, the worker hears it when it is
//! done and has to undo its work. Until then nobody can ask again, so orders do not pile up behind a driver that hangs.

/// `O` is the order, `R` what comes out of it. Both sides keep the desk behind a lock.
#[derive(Debug, Default)]
pub enum Desk<O, R> {
    #[default]
    Free,
    Asked(O),
    Working,
    /// The one who asked has gone.
    Unwanted,
    Done(R),
}

/// What is there when nobody wants to wait any longer.
#[derive(Debug, PartialEq, Eq)]
pub enum End<R> {
    /// It has come just now.
    Done(R),
    /// The worker was busy with something else, so this says nothing about the order.
    NotBegun,
    /// The worker is at it and hears later that nobody waits.
    Begun,
}

impl<O, R> Desk<O, R> {
    /// `false` if the worker is still busy.
    pub fn ask(&mut self, order: O) -> bool {
        let free = matches!(self, Self::Free);
        if free {
            *self = Self::Asked(order);
        }
        free
    }

    /// For the worker: the next order.
    pub fn take(&mut self) -> Option<O> {
        match core::mem::replace(self, Self::Working) {
            Self::Asked(o) => Some(o),
            other => {
                *self = other;
                None
            }
        }
    }

    /// For the worker. Gives the result back if nobody waits for it.
    pub fn finish(&mut self, result: R) -> Option<R> {
        if matches!(self, Self::Working) {
            *self = Self::Done(result);
            None
        } else {
            *self = Self::Free;
            Some(result)
        }
    }

    /// The result, if it is there.
    pub fn collect(&mut self) -> Option<R> {
        match core::mem::replace(self, Self::Free) {
            Self::Done(r) => Some(r),
            other => {
                *self = other;
                None
            }
        }
    }

    /// Stops waiting.
    pub fn give_up(&mut self) -> End<R> {
        match core::mem::replace(self, Self::Unwanted) {
            Self::Done(r) => {
                *self = Self::Free;
                End::Done(r)
            }
            Self::Free | Self::Asked(_) => {
                *self = Self::Free;
                End::NotBegun
            }
            Self::Working | Self::Unwanted => End::Begun,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn an_order_and_its_result() {
        let mut d = Desk::default();
        assert_eq!((d.take(), d.collect()), (None, None));
        assert!(d.ask(1) && !d.ask(2));
        assert_eq!((d.take(), d.take(), d.collect()), (Some(1), None, None));
        assert!(!d.ask(2));
        assert_eq!(d.finish("a"), None);
        assert!(!d.ask(2), "the result is still there");
        assert_eq!((d.collect(), d.collect()), (Some("a"), None));
        assert!(d.ask(2));
    }

    #[test]
    fn a_result_that_comes_too_late_goes_back() {
        let mut d = Desk::default();
        d.ask(1);
        assert_eq!(d.give_up(), End::NotBegun);
        assert_eq!(d.take(), None);
        d.ask(2);
        d.take();
        assert_eq!(d.give_up(), End::Begun);
        for _ in 0..3 {
            assert!(!d.ask(3), "still busy");
            assert_eq!((d.collect(), d.take(), d.give_up()), (None, None, End::Begun));
        }
        assert_eq!(d.finish("late"), Some("late"));
        assert!(d.ask(3));
        d.take();
        d.finish("just now");
        assert_eq!(d.give_up(), End::Done("just now"));
        assert!(d.ask(4));
    }
}
