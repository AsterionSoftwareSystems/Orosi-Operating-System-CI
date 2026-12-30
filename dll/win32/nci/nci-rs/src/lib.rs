//! Network Configuration Interface: setting a connection's name.
//!
//! The interface is undocumented, so it is written here rather than in C.
//! The crate has no heap and no panic path: every buffer is a fixed array,
//! every bound is checked, and every failure leaves as a Win32 error code.
//!
//! Everything this file asserts about behaviour was measured on Windows 11
//! 26100.1742 and is recorded in net/nci/win11-26100-nci-setconnectionname.txt.
//! Where a measurement is missing, the code says so rather than guessing.

#![cfg_attr(not(feature = "std"), no_std)]

use core::ffi::c_void;

type Dword = u32;
type Wchar = u16;
type Hkey = *mut c_void;

const HKEY_LOCAL_MACHINE: Hkey = 0x8000_0002u32 as usize as Hkey;
const KEY_SET_VALUE: Dword = 0x0002;
const KEY_QUERY_VALUE: Dword = 0x0001;
const KEY_ENUMERATE_SUB_KEYS: Dword = 0x0008;
const REG_SZ: Dword = 1;

const ERROR_SUCCESS: Dword = 0;
/* ERROR_FILE_NOT_FOUND (2) is what a missing adapter key gives; it comes
 * back from the registry itself rather than being written here. */
const ERROR_INVALID_PARAMETER: Dword = 87;
const ERROR_DUP_NAME: Dword = 52;
const ERROR_NO_MORE_ITEMS: Dword = 259;
/// What Windows returns for a null GUID. Measured, and not a code with a
/// name anyone here recognises; it is reproduced because it was measured.
const ERROR_NULL_GUID_MEASURED: Dword = 6009;

/// The longest name accepted, in characters, not counting the terminator.
///
/// Measured: 255 and 256 are accepted, 257 is refused, and so is every
/// length from there to 1024. So 256 is the limit itself and not merely the
/// longest length anyone tried.
const MAX_NAME_CHARS: usize = 256;

/// SYSTEM\CurrentControlSet\Control\Network\{4D36E972-...}\{guid}\Connection,
/// value Name. Measured: that is the only value the call writes, and
/// PnPInstanceId beside it is left alone.
const NETWORK_KEY: &str =
    "SYSTEM\\CurrentControlSet\\Control\\Network\\{4D36E972-E325-11CE-BFC1-08002BE10318}";
const CONNECTION_SUBKEY: &str = "Connection";
const NAME_VALUE: &str = "Name";

/// Longest path this builds, with room to spare: the class key is 79
/// characters, a backslash, a braced GUID is 38, a backslash, "Connection"
/// is 10, and a terminator, which is 130 in all.
const PATH_CHARS: usize = 160;

extern "system" {
    fn RegOpenKeyExW(
        key: Hkey,
        sub: *const Wchar,
        options: Dword,
        desired: Dword,
        out: *mut Hkey,
    ) -> Dword;
    fn RegCloseKey(key: Hkey) -> Dword;
    fn RegSetValueExW(
        key: Hkey,
        value: *const Wchar,
        reserved: Dword,
        ty: Dword,
        data: *const u8,
        size: Dword,
    ) -> Dword;
    fn RegQueryValueExW(
        key: Hkey,
        value: *const Wchar,
        reserved: *mut Dword,
        ty: *mut Dword,
        data: *mut u8,
        size: *mut Dword,
    ) -> Dword;
    fn RegEnumKeyExW(
        key: Hkey,
        index: Dword,
        name: *mut Wchar,
        name_chars: *mut Dword,
        reserved: *mut Dword,
        class: *mut Wchar,
        class_chars: *mut Dword,
        written: *mut c_void,
    ) -> Dword;
}

/// A fixed buffer that holds a NUL-terminated wide string and refuses to
/// overflow: once full it stays full and `ok` goes false, so a caller cannot
/// build a half path and use it.
struct WBuf<const N: usize> {
    buf: [Wchar; N],
    len: usize,
    ok: bool,
}

impl<const N: usize> WBuf<N> {
    const fn new() -> Self {
        WBuf { buf: [0; N], len: 0, ok: true }
    }

    fn push(&mut self, c: Wchar) {
        /* N - 1 at most, so the terminator always has room. */
        match self.buf.get_mut(self.len) {
            Some(slot) if self.len + 1 < N => {
                *slot = c;
                self.len = self.len.saturating_add(1);
            }
            _ => self.ok = false,
        }
    }

    fn push_str(&mut self, s: &str) {
        for c in s.encode_utf16() {
            self.push(c);
        }
    }

    fn push_wide(&mut self, s: &[Wchar]) {
        for &c in s {
            if c == 0 {
                break;
            }
            self.push(c);
        }
    }

    fn as_ptr(&self) -> *const Wchar {
        self.buf.as_ptr()
    }
}

const HEX: [u8; 16] = *b"0123456789abcdef";

/// One hex digit of a nibble, without an index that could fail.
const fn hex(nibble: u32) -> u8 {
    HEX[(nibble & 0xF) as usize]
}

/// Formats a GUID the way the registry key is named: braced, lower case,
/// 8-4-4-4-12. The fields are read from the caller's 16 bytes in the layout
/// a GUID has on this platform.
///
/// # Safety
/// `guid` must point to 16 readable bytes.
unsafe fn guid_to_wide(guid: *const u8) -> [Wchar; 39] {
    let mut out = [0u16; 39];
    let b = |i: usize| *guid.add(i);
    let d1 = u32::from_le_bytes([b(0), b(1), b(2), b(3)]);
    let d2 = u16::from_le_bytes([b(4), b(5)]);
    let d3 = u16::from_le_bytes([b(6), b(7)]);
    let mut at = 0usize;
    let put = |c: u8, out: &mut [u16; 39], at: &mut usize| {
        if let Some(slot) = out.get_mut(*at) {
            *slot = c as u16;
            *at = at.saturating_add(1);
        }
    };
    put(b'{', &mut out, &mut at);
    for shift in (0..8).rev() {
        put(hex(d1 >> (shift * 4)), &mut out, &mut at);
    }
    put(b'-', &mut out, &mut at);
    for shift in (0..4).rev() {
        put(hex((d2 as u32) >> (shift * 4)), &mut out, &mut at);
    }
    put(b'-', &mut out, &mut at);
    for shift in (0..4).rev() {
        put(hex((d3 as u32) >> (shift * 4)), &mut out, &mut at);
    }
    put(b'-', &mut out, &mut at);
    for i in 8..10 {
        put(hex((b(i) >> 4) as u32), &mut out, &mut at);
        put(hex(b(i) as u32), &mut out, &mut at);
    }
    put(b'-', &mut out, &mut at);
    for i in 10..16 {
        put(hex((b(i) >> 4) as u32), &mut out, &mut at);
        put(hex(b(i) as u32), &mut out, &mut at);
    }
    put(b'}', &mut out, &mut at);
    out
}

/// ASCII-case-insensitive comparison of two NUL-terminated wide strings.
///
/// Measured: Windows folds ASCII only. Two connections whose names differ
/// in ASCII case collide, and two whose names differ only in non-ASCII case
/// do not: it refused "WG Soft Name" beside "wg soft name", and accepted
/// both "Unï" beside "unï" and "Istanbul" with U+0130 beside "istanbul".
fn wide_eq_ignore_ascii_case(a: &[Wchar], b: &[Wchar]) -> bool {
    let fold = |c: Wchar| {
        if (b'A' as Wchar..=b'Z' as Wchar).contains(&c) {
            c.wrapping_add(32)
        } else {
            c
        }
    };
    let mut i = 0usize;
    loop {
        let (x, y) = (
            a.get(i).copied().unwrap_or(0),
            b.get(i).copied().unwrap_or(0),
        );
        if fold(x) != fold(y) {
            return false;
        }
        if x == 0 {
            return true;
        }
        i += 1;
    }
}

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

/// Whether any other connection already carries `name`.
///
/// Measured: Windows refuses a name another connection holds, with
/// ERROR_DUP_NAME, and changes nothing.
unsafe fn name_is_taken(ours: &[Wchar], name: &[Wchar]) -> bool {
    let mut class_key: Hkey = core::ptr::null_mut();
    let mut path: WBuf<PATH_CHARS> = WBuf::new();
    path.push_str(NETWORK_KEY);
    if !path.ok {
        return false;
    }
    if RegOpenKeyExW(
        HKEY_LOCAL_MACHINE,
        path.as_ptr(),
        0,
        KEY_ENUMERATE_SUB_KEYS,
        &mut class_key,
    ) != ERROR_SUCCESS
    {
        return false;
    }

    let mut taken = false;
    let mut index: Dword = 0;
    loop {
        let mut sub = [0u16; 64];
        let mut chars: Dword = sub.len() as Dword;
        let status = RegEnumKeyExW(
            class_key,
            index,
            sub.as_mut_ptr(),
            &mut chars,
            core::ptr::null_mut(),
            core::ptr::null_mut(),
            core::ptr::null_mut(),
            core::ptr::null_mut(),
        );
        if status == ERROR_NO_MORE_ITEMS {
            break;
        }
        index = index.wrapping_add(1);
        if status != ERROR_SUCCESS {
            continue;
        }
        if wide_eq_ignore_ascii_case(&sub, ours) {
            continue;
        }

        let mut conn: WBuf<PATH_CHARS> = WBuf::new();
        conn.push_str(NETWORK_KEY);
        conn.push(b'\\' as Wchar);
        conn.push_wide(&sub);
        conn.push(b'\\' as Wchar);
        conn.push_str(CONNECTION_SUBKEY);
        if !conn.ok {
            continue;
        }

        let mut conn_key: Hkey = core::ptr::null_mut();
        if RegOpenKeyExW(
            HKEY_LOCAL_MACHINE,
            conn.as_ptr(),
            0,
            KEY_QUERY_VALUE,
            &mut conn_key,
        ) != ERROR_SUCCESS
        {
            continue;
        }

        let mut value = [0u16; MAX_NAME_CHARS + 1];
        let mut size: Dword = value.len().saturating_mul(2) as Dword;
        let mut ty: Dword = 0;
        let mut name_value: WBuf<8> = WBuf::new();
        name_value.push_str(NAME_VALUE);
        let read = RegQueryValueExW(
            conn_key,
            name_value.as_ptr(),
            core::ptr::null_mut(),
            &mut ty,
            value.as_mut_ptr() as *mut u8,
            &mut size,
        );
        RegCloseKey(conn_key);
        if read == ERROR_SUCCESS && ty == REG_SZ {
            /* A value that filled the buffer need not be terminated, so the
             * last character is made the terminator before it is compared. */
            if let Some(last) = value.last_mut() {
                *last = 0;
            }
            if wide_eq_ignore_ascii_case(&value, name) {
                taken = true;
                break;
            }
        }
    }

    RegCloseKey(class_key);
    taken
}

/// Sets the name of the connection belonging to `guid`.
///
/// Measured on Windows 11 26100.1742: writes Name under the adapter's
/// Connection key and nothing else, returns a Win32 error code, and the
/// change is visible to readers at once. A GUID with no adapter behind it
/// gives ERROR_FILE_NOT_FOUND, a name another connection holds gives
/// ERROR_DUP_NAME, an empty name gives ERROR_INVALID_PARAMETER, and a
/// caller who is not an administrator gives ERROR_ACCESS_DENIED, which
/// comes back from the registry itself here.
///
/// # Safety
/// `guid` points to 16 readable bytes and `name` to a NUL-terminated wide
/// string, both owned by the caller for the length of the call.
#[no_mangle]
pub unsafe extern "C" fn nci_set_connection_name(
    guid: *const c_void,
    name: *const Wchar,
) -> Dword {
    if guid.is_null() {
        return ERROR_NULL_GUID_MEASURED;
    }
    if name.is_null() {
        /* Windows appears to fault here rather than return; a crash is not
         * worth copying, so this refuses instead and the difference is
         * written down rather than hidden. */
        return ERROR_INVALID_PARAMETER;
    }

    let len = match wcsnlen(name, MAX_NAME_CHARS) {
        None | Some(0) => return ERROR_INVALID_PARAMETER,
        Some(n) => n,
    };

    let guid_wide = guid_to_wide(guid as *const u8);

    if name_is_taken(&guid_wide, core::slice::from_raw_parts(name, len.saturating_add(1))) {
        return ERROR_DUP_NAME;
    }

    let mut path: WBuf<PATH_CHARS> = WBuf::new();
    path.push_str(NETWORK_KEY);
    path.push(b'\\' as Wchar);
    path.push_wide(&guid_wide);
    path.push(b'\\' as Wchar);
    path.push_str(CONNECTION_SUBKEY);
    if !path.ok {
        return ERROR_INVALID_PARAMETER;
    }

    let mut key: Hkey = core::ptr::null_mut();
    let status = RegOpenKeyExW(
        HKEY_LOCAL_MACHINE,
        path.as_ptr(),
        0,
        KEY_SET_VALUE,
        &mut key,
    );
    if status != ERROR_SUCCESS {
        /* An adapter that is not there has no key, which is the same answer
         * Windows gives: ERROR_FILE_NOT_FOUND. An access failure comes back
         * as itself. */
        return status;
    }

    let mut name_value: WBuf<8> = WBuf::new();
    name_value.push_str(NAME_VALUE);
    let bytes = (len.saturating_add(1).saturating_mul(2)) as Dword;
    let status = RegSetValueExW(
        key,
        name_value.as_ptr(),
        0,
        REG_SZ,
        name as *const u8,
        bytes,
    );
    RegCloseKey(key);
    status
}

#[cfg(not(feature = "std"))]
#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    loop {}
}
