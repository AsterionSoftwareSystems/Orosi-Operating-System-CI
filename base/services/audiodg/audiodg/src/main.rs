// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright 2026 Leeway Open Software
//! audiodg.exe: the audio engine of Orosi, the one process that mixes all shared sound.
//!
//! Independent Orosi implementation. AudioSrv starts it with `/run`, sends requests through the pipe that is the standard
//! input, and reads the answers from the standard output. When AudioSrv closes the pipe, the engine ends. Started in any
//! other way it writes an event and does nothing.
//!
//! `/test-panic` exists only in builds with the feature `testhooks` and proves that a panic ends the process.
//!
//! Panics: `panic = "abort"` in Cargo.toml (R29). The panic hook writes the
//! panic message to the event log first, so a crash leaves a record instead
//! of a silent abort. The abort itself ends the process at once.

#![cfg_attr(feature = "testhooks", allow(dead_code))]
#![windows_subsystem = "windows"]

mod control;
mod endpoint;

use std::ffi::OsStr;
use std::iter::once;
use std::os::windows::ffi::OsStrExt;
use std::ptr;

const EVENT_SOURCE_NAME: &str = "audiodg";
const EVENT_ID_STARTED: u32 = 1;
const EVENT_ID_STOPPED: u32 = 2;
const EVENT_ID_REFUSED: u32 = 3;
const EVENT_ID_PANIC: u32 = 4;
const EVENT_ID_FAILED: u32 = 5;
const EVENT_ID_DEVICE: u32 = 6;
const EVENT_ID_GAPS: u32 = 7;

const EXIT_OK: i32 = 0;
const EXIT_REFUSED: i32 = 1;
const EXIT_FAILED: i32 = 2;

/// Event type, with the numbers of ReportEventW.
#[derive(Clone, Copy)]
enum Kind {
    Error = 1,
    Information = 4,
}

#[link(name = "advapi32")]
extern "system" {
    fn RegisterEventSourceW(lpUNCServerName: *const u16, lpSourceName: *const u16) -> *mut core::ffi::c_void;
    fn DeregisterEventSource(hEventLog: *mut core::ffi::c_void) -> i32;
    fn ReportEventW(
        hEventLog: *mut core::ffi::c_void,
        wType: u16,
        wCategory: u16,
        dwEventID: u32,
        lpUserSid: *const core::ffi::c_void,
        wNumStrings: u16,
        dwDataSize: u32,
        lpStrings: *const *const u16,
        lpRawData: *const core::ffi::c_void,
    ) -> i32;
}

fn wide(s: &str) -> Vec<u16> {
    OsStr::new(s).encode_wide().chain(once(0)).collect()
}

fn report(kind: Kind, event_id: u32, text: &str) {
    // SAFETY: `source` and `strings` are NUL-terminated wide strings that
    // outlive the call; ReportEventW copies its inputs, so borrowing stack
    // memory is sound. The handle returned by RegisterEventSourceW is valid
    // from the null check until DeregisterEventSource releases it.
    let source = wide(EVENT_SOURCE_NAME);
    let message = wide(text);
    unsafe {
        let h = RegisterEventSourceW(ptr::null(), source.as_ptr());
        if h.is_null() {
            return;
        }
        let strings: [*const u16; 1] = [message.as_ptr()];
        ReportEventW(
            h,
            kind as u16,
            0,
            event_id,
            ptr::null(),
            1,
            0,
            strings.as_ptr(),
            ptr::null(),
        );
        DeregisterEventSource(h);
    }
}

fn install_panic_hook() {
    std::panic::set_hook(Box::new(|info| {
        let msg = format!("audiodg panic (aborting): {info}");
        report(Kind::Error, EVENT_ID_PANIC, &msg);
    }));
}

fn run() -> i32 {
    report(Kind::Information, EVENT_ID_STARTED, "The audio engine has started.");
    match control::serve() {
        Ok(()) => {
            report(Kind::Information, EVENT_ID_STOPPED, "The audio engine has ended, because the audio service closed its connection.");
            EXIT_OK
        }
        Err(why) => {
            report(Kind::Error, EVENT_ID_FAILED, &format!("The audio engine has ended: {why}"));
            EXIT_FAILED
        }
    }
}

fn main() {
    install_panic_hook();

    let mut args = std::env::args().skip(1);
    let first = args.next();

    match first.as_deref() {
        Some("/run") => std::process::exit(run()),
        #[cfg(feature = "testhooks")]
        Some("/test-panic") => panic!("deliberate test panic (testhooks build)"),
        _ => {
            report(Kind::Error, EVENT_ID_REFUSED, "The audio engine was not started by the audio service and does nothing.");
            std::process::exit(EXIT_REFUSED);
        }
    }
}
