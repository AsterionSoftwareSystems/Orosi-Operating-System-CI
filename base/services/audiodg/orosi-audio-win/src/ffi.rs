// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Declarations of the system functions that are used
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use core::ffi::c_void;

pub type Raw = *mut c_void;

pub const FILE_MAP_WRITE: u32 = 2;
pub const FILE_MAP_READ: u32 = 4;
pub const WAIT_OBJECT_0: u32 = 0;
pub const INFINITE: u32 = u32::MAX;

#[link(name = "kernel32")]
extern "system" {
    pub fn CloseHandle(h: Raw) -> i32;
    pub fn CreateEventW(security: *const c_void, manual: i32, set: i32, name: *const u16) -> Raw;
    pub fn CreateWaitableTimerW(security: *const c_void, manual: i32, name: *const u16) -> Raw;
    pub fn GetLastError() -> u32;
    pub fn GetStdHandle(which: u32) -> Raw;
    pub fn MapViewOfFile(section: Raw, access: u32, high: u32, low: u32, bytes: usize) -> *mut c_void;
    pub fn QueryPerformanceCounter(v: *mut i64) -> i32;
    pub fn QueryPerformanceFrequency(v: *mut i64) -> i32;
    pub fn ReadFile(h: Raw, to: *mut u8, bytes: u32, done: *mut u32, overlapped: *mut c_void) -> i32;
    pub fn SetEvent(h: Raw) -> i32;
    pub fn SetWaitableTimer(h: Raw, due: *const i64, period: i32, routine: *const c_void, arg: *const c_void, resume: i32) -> i32;
    pub fn UnmapViewOfFile(p: *const c_void) -> i32;
    pub fn WaitForMultipleObjects(n: u32, h: *const Raw, all: i32, ms: u32) -> u32;
    pub fn WriteFile(h: Raw, from: *const u8, bytes: u32, done: *mut u32, overlapped: *mut c_void) -> i32;
}
