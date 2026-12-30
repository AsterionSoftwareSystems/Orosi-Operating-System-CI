//! Network Configuration Interface: setting a connection's name.
//!
//! The interface is undocumented, so it is written here rather than in C.
//! The crate has no heap and no panic path: every buffer is a fixed array,
//! every bound is checked, and every failure leaves as a Win32 error code.
//!
//! This holds the argument checks only. Writing the name needs the measured
//! answers to where it is kept and what a duplicate or an over-long one does,
//! and reporting a success without writing is worse than refusing, so until
//! the write lands the call says it is not supported.

#![cfg_attr(not(feature = "std"), no_std)]

use core::ffi::c_void;

type Dword = u32;
type Wchar = u16;

const ERROR_INVALID_PARAMETER: Dword = 87;
const ERROR_NOT_SUPPORTED: Dword = 50;

/// The longest name a caller may give, in characters, not counting the
/// terminator. Everything that reads a connection name holds it in a fixed
/// field, so a longer one is refused rather than cut in half.
const MAX_NAME_CHARS: usize = 256;

/// The length of a NUL-terminated wide string in characters, or None if it
/// runs past `limit`, which is how this stays off the end of a buffer the
/// caller may have got wrong.
///
/// # Safety
/// `s` must be a NUL-terminated wide string the caller owns.
unsafe fn wcsnlen(s: *const Wchar, limit: usize) -> Option<usize> {
    let mut n = 0usize;
    while n <= limit {
        if *s.add(n) == 0 {
            return Some(n);
        }
        n = n.saturating_add(1);
    }
    None
}

/// Sets the name of the connection belonging to `guid`.
///
/// # Safety
/// `guid` points to 16 readable bytes and `name` to a NUL-terminated wide
/// string, both owned by the caller for the length of the call.
#[no_mangle]
pub unsafe extern "C" fn nci_set_connection_name(
    guid: *const c_void,
    name: *const Wchar,
) -> Dword {
    if guid.is_null() || name.is_null() {
        return ERROR_INVALID_PARAMETER;
    }

    match wcsnlen(name, MAX_NAME_CHARS) {
        None | Some(0) => return ERROR_INVALID_PARAMETER,
        Some(_) => {}
    }

    ERROR_NOT_SUPPORTED
}

#[cfg(not(feature = "std"))]
#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    loop {}
}
