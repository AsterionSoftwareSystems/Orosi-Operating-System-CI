// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Where a stream of the mixer belongs
// COPYRIGHT:   Copyright 2026 Leeway Open Software

/// Where a member belongs: the Windows session of its program, and for a recording whether it hears only that session.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Place {
    pub session: Option<u32>,
    pub own_session: bool,
    /// A recording that hears nothing: it opens and starts, but no packet reaches it.
    pub silent: bool,
}
