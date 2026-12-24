// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     The local RPC endpoint of the service
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::ffi::{self, Raw};
use crate::handle::SystemError;
use crate::text::{Descriptor, Text};
use core::ptr::{null, null_mut};

/// Connections at the same time. Every one of them has a thread in this process.
pub struct Connections {
    pub process: u32,
    pub user: u32,
    pub weak_user: u32,
    pub all: u32,
}

/// The server side of an interface that widl has made.
#[derive(Clone, Copy)]
pub struct Interface(Raw);

impl Interface {
    /// # Safety
    /// `spec` is the interface handle from the generated server file.
    pub unsafe fn new(spec: Raw) -> Self {
        Self(spec)
    }
}

/// Opens the endpoint and starts to accept calls. `access` is the text form of its security descriptor.
pub fn serve(interface: Interface, endpoint: &str, access: &str, most: &Connections) -> Result<(), SystemError> {
    const LISTEN: u32 = 1234;
    const ALREADY_LISTENING: i32 = 1713;
    const LOCAL_ONLY: u32 = 0x20;
    let (kind, name) = (Text::<16>::new("ncalrpc"), Text::<64>::new(endpoint));
    let access = Descriptor::new(access)?;
    // SAFETY: strings that end with zero, a valid descriptor, and an interface that lives as long as the program.
    unsafe {
        check(ffi::RpcServerUseProtseqEpW(kind.pointer()?, LISTEN, name.pointer()?, access.raw()))?;
        check(ffi::I_RpcServerSetConnectionLimits(name.pointer()?, most.process, most.user, most.weak_user, most.all))?;
        check(ffi::RpcServerRegisterIfEx(interface.0, null(), null_mut(), LOCAL_ONLY, LISTEN, null()))?;
        match ffi::RpcServerListen(1, LISTEN, 1) {
            ALREADY_LISTENING => Ok(()),
            status => check(status),
        }
    }
}

/// Accepts no more connections and calls. Does not wait for those that run.
pub fn stop_listening() {
    // SAFETY: no arguments. Fails and does nothing if `serve` has not succeeded.
    unsafe { ffi::RpcMgmtStopServerListening(null_mut()) };
}

/// Waits for the calls that still run, without a limit.
pub fn end(interface: Interface) {
    // SAFETY: the interface was registered by `serve`; otherwise the call fails and does nothing.
    unsafe { ffi::RpcServerUnregisterIf(interface.0, null(), 1) };
}

fn check(status: i32) -> Result<(), SystemError> {
    if status == 0 { Ok(()) } else { Err(SystemError(status as u32)) }
}

/// Memory for the generated server file.
pub fn allocate(bytes: usize) -> Raw {
    // SAFETY: the heap of the process always exists.
    unsafe { ffi::HeapAlloc(ffi::GetProcessHeap(), 0, bytes) }
}

/// # Safety
/// `p` came from `allocate` and is not used any more.
pub unsafe fn free(p: Raw) {
    // SAFETY: as promised by the caller. A null pointer is allowed.
    unsafe { ffi::HeapFree(ffi::GetProcessHeap(), 0, p) };
}
