// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Entries in the event log
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::ffi;
use crate::text::Text;
use core::ptr::{null, null_mut};

/// Writes an error into the application log. Waits for the event log, so no thread that others wait for may call it.
pub fn report_error(source: &str, id: u32, text: &str) {
    let (source, text) = (Text::<32>::new(source), Text::<300>::new(text));
    let (Ok(source), Ok(text)) = (source.pointer(), text.pointer()) else { return };
    // SAFETY: both texts end with zero and live until the end of the function; the handle is closed once.
    unsafe {
        let log = ffi::RegisterEventSourceW(null(), source);
        if !log.is_null() {
            ffi::ReportEventW(log, ffi::EVENTLOG_ERROR_TYPE, 0, id, null_mut(), 1, 0, &text, null());
            ffi::DeregisterEventSource(log);
        }
    }
}
