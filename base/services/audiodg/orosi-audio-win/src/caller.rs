// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Programs that use the service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

//! Which user a caller is and what it may do comes from the connection. The process is only used to give it handles, and
//! only if it belongs to the same user and Windows session as the connection.

use crate::ffi::{self, Raw};
use crate::handle::{Event, Handle, SystemError};
use core::num::NonZeroU32;
use alloc::vec::Vec;
use core::mem::size_of;
use core::ptr::null_mut;

const ACCESS_DENIED: SystemError = SystemError(5);
const INVALID_HANDLE: SystemError = SystemError(6);
const LOW: u32 = 0x1000;
const MEDIUM: u32 = 0x2000;

/// A binding handle that rpcrt4 has given to a server routine.
#[derive(Clone, Copy)]
pub struct Binding(Raw);

impl Binding {
    /// # Safety
    /// `h` is the binding handle of the call that this thread carries out now.
    pub unsafe fn new(h: Raw) -> Self {
        Self(h)
    }
}

/// The user id (SID) of a caller.
#[derive(Clone, Copy, PartialEq, Eq)]
pub struct User {
    sid: [u8; 68],
    bytes: usize,
}

impl User {
    pub fn sid(&self) -> &[u8] {
        self.sid.get(..self.bytes).unwrap_or(&[])
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
struct Identity {
    user: User,
    session: u32,
    weak: bool,
    boxed: bool,
    may_record: bool,
    may_record_own: bool,
    microphone: bool,
}

pub struct Caller {
    pub process: Handle,
    pub process_id: u32,
    pub user: User,
    /// The number of the Windows session.
    pub session: u32,
    /// Restricted, below medium integrity, or in an AppContainer.
    pub weak: bool,
    /// Restricted or in an AppContainer.
    pub boxed: bool,
    /// What the computer plays, which comes from the programs of all users.
    pub may_record: bool,
    /// Only what the programs of its own Windows session play; set when `may_record` is not.
    pub may_record_own: bool,
    /// An AppContainer that holds the microphone capability. Without it, what its own session plays reaches it as silence.
    pub microphone: bool,
}

impl Caller {
    pub fn of(binding: Binding) -> Result<Self, SystemError> {
        // SAFETY: the binding belongs to the running call.
        let status = unsafe { ffi::RpcImpersonateClient(binding.0) };
        if status != 0 {
            return Err(SystemError(status as u32));
        }
        // SAFETY: a place for the handle.
        let token = open_token(|access, token| unsafe { ffi::OpenThreadToken(ffi::GetCurrentThread(), access, 1, token) });
        // SAFETY: the thread always stops acting as the client.
        unsafe {
            if ffi::RpcRevertToSelfEx(binding.0) != 0 {
                // carrying on as somebody else would be worse than ending
                ffi::TerminateProcess(ffi::GetCurrentProcess(), 1);
            }
        }
        let connection = identity(&token?)?;

        let mut process = null_mut();
        let access = ffi::PROCESS_DUP_HANDLE | ffi::PROCESS_QUERY_INFORMATION | ffi::SYNCHRONIZE;
        // SAFETY: as above.
        let status = unsafe { ffi::I_RpcOpenClientProcess(binding.0, access, &mut process) };
        if status != 0 {
            return Err(SystemError(status as u32));
        }
        let process = Handle::new(process)?;
        // SAFETY: an open handle.
        let process_id = unsafe { ffi::GetProcessId(process.raw()) };
        // SAFETY: an open handle and a place for the new one.
        let own = identity(&open_token(|access, token| unsafe { ffi::OpenProcessToken(process.raw(), access, token) })?)?;
        if own.user != connection.user || own.session != connection.session {
            return Err(ACCESS_DENIED);
        }
        // a program may lock itself down after it has connected, so the weaker one of the two counts
        let may_record = connection.may_record && own.may_record;
        let some = |i: &Identity| i.may_record || i.may_record_own;
        let may_record_own = !may_record && some(&connection) && some(&own);
        let microphone = connection.microphone && own.microphone;
        Ok(Self { process, process_id, user: connection.user, session: connection.session, weak: connection.weak || own.weak, boxed: connection.boxed || own.boxed, may_record, may_record_own, microphone })
    }
}

/// Copying the token is needed only to find out whether the caller may record. Without that right it can still play.
fn open_token(open: impl Fn(u32, *mut Raw) -> i32) -> Result<Handle, SystemError> {
    let mut token = null_mut();
    if open(ffi::TOKEN_QUERY | ffi::TOKEN_DUPLICATE, &mut token) == 0 && open(ffi::TOKEN_QUERY, &mut token) == 0 {
        return Err(SystemError::last());
    }
    Handle::new(token)
}

fn identity(token: &Handle) -> Result<Identity, SystemError> {
    let mut user = User { sid: [0; 68], bytes: 0 };
    sid(token, ffi::TOKEN_USER, |sid| user = sid)?;
    let session = number(token, ffi::TOKEN_SESSION_ID)?;
    let container = number(token, ffi::TOKEN_IS_APP_CONTAINER)?;
    // SAFETY: open handle.
    let restricted = unsafe { ffi::IsTokenRestricted(token.raw()) } != 0;
    let mut level = 0;
    // a label has one part, which is the level
    sid(token, ffi::TOKEN_INTEGRITY_LEVEL, |sid| level = sid.sid().last_chunk::<4>().map_or(0, |v| u32::from_le_bytes(*v)))?;
    let boxed = restricted || container != 0;
    let may_record = container == 0 && level >= LOW && is_ordinary(token).unwrap_or(false);
    // Windows 11 lets an AppContainer record what plays in its own Windows session
    let may_record_own = container != 0 && level >= LOW;
    let microphone = container != 0 && has_capability(token, &MICROPHONE).unwrap_or(false);
    Ok(Identity { user, session, weak: boxed || level < MEDIUM, boxed, may_record, may_record_own, microphone })
}

/// The capability "microphone": S-1-15-3-787448254-1207972858-3558633622-1059886964.
const MICROPHONE: [u8; 28] = {
    let mut s = [0u8; 28];
    s[0] = 1;
    s[1] = 5;
    s[7] = 15;
    let parts: [u32; 5] = [3, 787_448_254, 1_207_972_858, 3_558_633_622, 1_059_886_964];
    let mut i = 0;
    while i < 5 {
        let b = parts[i].to_le_bytes();
        s[8 + 4 * i] = b[0];
        s[9 + 4 * i] = b[1];
        s[10 + 4 * i] = b[2];
        s[11 + 4 * i] = b[3];
        i += 1;
    }
    s
};

/// Whether the capabilities of the token hold `wanted`.
fn has_capability(token: &Handle, wanted: &[u8]) -> Result<bool, SystemError> {
    let mut n = 0;
    // SAFETY: asks only for the length.
    unsafe { ffi::GetTokenInformation(token.raw(), ffi::TOKEN_CAPABILITIES, null_mut(), 0, &mut n) };
    if n == 0 {
        return Err(SystemError::last());
    }
    // TOKEN_GROUPS: a count, then pairs of a SID pointer and attributes; usize keeps the pointers aligned
    let mut b: Vec<usize> = Vec::new();
    b.try_reserve_exact(n as usize / size_of::<usize>() + 1).map_err(|_| SystemError(8))?;
    b.resize(n as usize / size_of::<usize>() + 1, 0);
    // SAFETY: a buffer with its length.
    if unsafe { ffi::GetTokenInformation(token.raw(), ffi::TOKEN_CAPABILITIES, b.as_mut_ptr().cast(), (b.len() * size_of::<usize>()) as u32, &mut n) } == 0 {
        return Err(SystemError::last());
    }
    let count = b[0] as u32 as usize;
    for i in 0..count {
        let Some(&sid) = b.get(1 + 2 * i) else { break };
        let sid = sid as Raw;
        // SAFETY: the system has put a valid SID there, inside the buffer.
        let bytes = unsafe { ffi::GetLengthSid(sid) } as usize;
        // SAFETY: as above, `bytes` long.
        if bytes == wanted.len() && unsafe { core::slice::from_raw_parts(sid.cast::<u8>(), bytes) } == wanted {
            return Ok(true);
        }
    }
    Ok(false)
}

/// Whether the token passes a check for Authenticated Users. One that has given up its usual groups does not, and a
/// restricted one has to pass with its second list too.
fn is_ordinary(token: &Handle) -> Result<bool, SystemError> {
    const RIGHT: u32 = 1;
    /// Owner and group are S-1-5-18. One entry gives `RIGHT` to S-1-5-11.
    static LIST: [u32; 18] = [0x8004_0001, 20, 32, 0, 44, 0x101, 0x0500_0000, 18, 0x101, 0x0500_0000, 18, 0x001C_0002, 1, 0x0014_0000, RIGHT, 0x101, 0x0500_0000, 11];
    const IDENTIFY: u32 = 1;
    let mapping = [RIGHT; 4];
    let mut privileges = [0u32; 16];
    let (mut bytes, mut granted, mut passed, mut copy) = (size_of_val(&privileges) as u32, 0, 0, null_mut());
    // SAFETY: an open token, a valid descriptor, and places for all results.
    unsafe {
        if ffi::DuplicateToken(token.raw(), IDENTIFY, &mut copy) == 0 {
            return Err(SystemError::last());
        }
        let copy = Handle::new(copy)?;
        if ffi::AccessCheck(LIST.as_ptr().cast(), copy.raw(), RIGHT, mapping.as_ptr(), privileges.as_mut_ptr().cast(), &mut bytes, &mut granted, &mut passed) == 0 {
            return Err(SystemError::last());
        }
    }
    Ok(passed != 0 && granted & RIGHT != 0)
}

#[repr(C, align(8))]
struct Buffer([u8; 200]);

/// Fills the buffer. What the system writes can contain pointers into it, so it must not be moved afterwards.
fn information(token: &Handle, class: u32, b: &mut [u8]) -> Result<(), SystemError> {
    let mut n = 0;
    // SAFETY: a buffer with its length.
    if unsafe { ffi::GetTokenInformation(token.raw(), class, b.as_mut_ptr().cast(), b.len() as u32, &mut n) } == 0 {
        return Err(SystemError::last());
    }
    Ok(())
}

fn number(token: &Handle, class: u32) -> Result<u32, SystemError> {
    // some classes accept no other length
    let mut b = [0; 4];
    information(token, class, &mut b).map(|()| u32::from_le_bytes(b))
}

/// For the two classes whose data start with `SID_AND_ATTRIBUTES`.
fn sid(token: &Handle, class: u32, to: impl FnOnce(User)) -> Result<(), SystemError> {
    let mut b = Buffer([0; 200]);
    information(token, class, &mut b.0)?;
    let mut u = User { sid: [0; 68], bytes: 0 };
    // SAFETY: the system has put the SID into the buffer, which has not moved.
    unsafe {
        let sid = b.0.as_ptr().cast::<Raw>().read();
        let n = ffi::GetLengthSid(sid) as usize;
        if ffi::CopySid(u.sid.len() as u32, u.sid.as_mut_ptr().cast(), sid) == 0 {
            return Err(SystemError::last());
        }
        u.bytes = n;
    }
    to(u);
    Ok(())
}

/// The program file, without a zero at the end. Empty if it is unknown or longer than 259 characters.
pub fn program_path(process: &Handle, to: &mut [u16; 260]) -> usize {
    let mut n = to.len() as u32;
    // SAFETY: an open handle, and a buffer with its length.
    if unsafe { ffi::QueryFullProcessImageNameW(process.raw(), 0, to.as_mut_ptr(), &mut n) } == 0 {
        return 0;
    }
    n as usize
}

/// 16 random bytes, marked as a random GUID.
pub fn new_guid() -> Result<[u8; 16], SystemError> {
    let mut g = [0u8; 16];
    // SAFETY: writes the buffer.
    if unsafe { ffi::SystemFunction036(g.as_mut_ptr(), g.len() as u32) } == 0 {
        return Err(SystemError(13)); // ERROR_INVALID_DATA
    }
    let [.., version, variant, _, _, _, _, _, _, _] = &mut g;
    (*version, *variant) = (*version & 0x0F | 0x40, *variant & 0x3F | 0x80);
    Ok(g)
}

/// What a program may do with a section of its stream.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum View {
    Read,
    ReadWrite,
}

/// Makes a handle in the program.
pub fn give(process: &Handle, h: &Handle, view: View) -> Result<NonZeroU32, SystemError> {
    let access = match view { View::Read => ffi::FILE_MAP_READ, View::ReadWrite => ffi::FILE_MAP_READ | ffi::FILE_MAP_WRITE };
    let mut there = null_mut();
    // SAFETY: open handles and a place for the result.
    if unsafe { ffi::DuplicateHandle(ffi::GetCurrentProcess(), h.raw(), process.raw(), &mut there, access, 0, 0) } == 0 {
        return Err(SystemError::last());
    }
    NonZeroU32::new(there as usize as u32).ok_or(INVALID_HANDLE)
}

/// Copies an event of the program. The program must be allowed to set it: the copy is made with the program's own rights,
/// and only a handle that had `EVENT_MODIFY_STATE` before is accepted.
///
/// Not for a thread that others depend on: a program can make this take as long as it likes.
pub fn take_event(process: &Handle, n: u32) -> Result<Event, SystemError> {
    // 0, the pseudo handles, and numbers that are no handles
    let n = NonZeroU32::new(n).filter(|n| n.get() & 3 == 0 && n.get() <= i32::MAX as u32).ok_or(INVALID_HANDLE)?;
    let mut h = null_mut();
    // SAFETY: open handles and a place for the result.
    if unsafe { ffi::DuplicateHandle(process.raw(), number_to_handle(n), ffi::GetCurrentProcess(), &mut h, 0, 0, ffi::DUPLICATE_SAME_ACCESS) } == 0 {
        return Err(SystemError::last());
    }
    let h = Handle::new(h)?;
    let mut basic = [0u32; 14];
    let mut kind = [0u64; 128];
    // SAFETY: buffers with their lengths. Type information starts with a UNICODE_STRING whose text lies in the buffer.
    let is_event = unsafe {
        if ffi::NtQueryObject(h.raw(), 0, basic.as_mut_ptr().cast(), size_of_val(&basic) as u32, null_mut()) < 0
            || ffi::NtQueryObject(h.raw(), 2, kind.as_mut_ptr().cast(), size_of_val(&kind) as u32, null_mut()) < 0
        {
            return Err(INVALID_HANDLE);
        }
        let name = kind.as_ptr().cast::<ffi::UnicodeString>().read();
        name.bytes == 10 && core::slice::from_raw_parts(name.text, 5).iter().copied().eq("Event".encode_utf16())
    };
    let granted = basic.get(1).copied().unwrap_or(0);
    if !is_event || granted & ffi::EVENT_MODIFY_STATE == 0 {
        return Err(INVALID_HANDLE);
    }
    Ok(Event::from_handle(h))
}

fn number_to_handle(n: NonZeroU32) -> Raw {
    n.get() as i32 as isize as Raw
}
