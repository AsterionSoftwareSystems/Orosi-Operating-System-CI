// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     What happens while Windows takes a device away
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Windows asks before it disables a device, and every handle to it has to be closed for that. Programs try again as soon
//! as their sound ends, so nobody gets the device back until Windows says how it went.

/// Windows may never say how it went.
const PATIENCE: u64 = 10_000;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Leave {
    #[default]
    Stays,
    /// Windows waits for the device.
    Asked,
    /// Closed at this time.
    Closed(u64),
    /// The device has gone, and somebody may still have it open.
    Gone,
}

impl Leave {
    /// The hub has to close the device.
    pub fn is_due(self) -> bool {
        matches!(self, Self::Asked | Self::Gone)
    }

    /// The hub has closed it.
    pub fn closed(self, now: u64) -> Self {
        match self {
            Self::Asked => Self::Closed(now),
            Self::Gone => Self::Stays,
            other => other,
        }
    }

    /// Whether programs may use the device.
    pub fn is_open(self, now: u64) -> bool {
        match self {
            Self::Stays => true,
            Self::Closed(at) => now.saturating_sub(at) >= PATIENCE,
            Self::Asked | Self::Gone => false,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn nobody_gets_the_device_until_it_is_known_how_it_went() {
        assert!(Leave::Stays.is_open(0) && !Leave::Stays.is_due());
        assert!(Leave::Asked.is_due() && !Leave::Asked.is_open(u64::MAX));
        let closed = Leave::Asked.closed(5);
        assert!(!closed.is_due() && !closed.is_open(5) && !closed.is_open(10_004) && closed.is_open(10_005));
        assert_eq!(closed.closed(9), closed, "the time stays");
        assert!(Leave::Gone.is_due() && !Leave::Gone.is_open(u64::MAX));
        assert_eq!(Leave::Gone.closed(5), Leave::Stays, "the next device may be there already");
        assert_eq!(Leave::Stays.closed(5), Leave::Stays);
    }
}
