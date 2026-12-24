// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Layouts, requests and checks for everything that crosses a process boundary
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Values from another process enter as bytes or plain integers and leave as checked types. Nothing here allocates or can panic on input.
#![no_std]
#![forbid(unsafe_code)]

#[cfg(test)]
extern crate std;

pub mod counter;
pub mod format;
pub mod layout;
pub mod message;
