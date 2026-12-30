//! The transport-layer NPI of tcpip.sys, the interface the socket layer uses instead of TDI.
//!
//! The interface is undocumented, so this crate is written from a measurement of Windows 11 26100
//! and holds the whole contract: the shape of a request, which slot does what, what completes
//! inside the call and what completes later, how a datagram endpoint comes to be, and who owns an
//! indicated buffer until it is given back. Nothing here allocates, locks or talks to the
//! transport: `tlprov.c` owns the pool memory, the dispatch tables it hands out, and the calls into
//! this driver's own UDP and address-file code.
//!
//! Every function that crosses out of this crate, and every function pointer that crosses into it,
//! carries the calling convention of the interface itself, which is what NTAPI means on each
//! machine, because the client's completion routines and event handlers are written the way the
//! interface describes them. On amd64 that is the convention this crate would use anyway; on i386
//! it is not, and the two sides would not even link.
//!
//! Contract, as measured:
//! * Every provider-level slot takes the client's binding handle and a request; every per-endpoint
//!   slot takes the endpoint handle and a request. A request starts with the client's completion
//!   routine, its context and a flags word, and the type-specific fields follow.
//! * A completion takes the request context, a status, and for the slots that make an object the
//!   new handle and its per-object dispatch table.
//! * Endpoint creation, bind, the local address and close complete synchronously, inside the call.
//!   A datagram send completes when the transport is done with it.
//! * A datagram endpoint is the base endpoint upgraded in place: the same handle comes back, with
//!   the message dispatch. It is not a second object.
//! * bind and the local address do not have slots of their own: they are control requests on the
//!   endpoint, at the internal level, option 8.
//! * The provider indicates a datagram as soon as it has one, before the application asks. The
//!   client keeps the buffers until it gives the list back through ReleaseIndicationList, so this
//!   crate indicates one datagram at a time and holds the endpoint's indication until then.
//!
//! `no_std`, no heap, panic-free by construction: no slicing or indexing that can fail, no
//! `unwrap`/`expect`/`assert!`, wrapping arithmetic only. Built with the FORBID_PANIC gate.

#![cfg_attr(not(feature = "std"), no_std)]
#![allow(non_snake_case)]

use core::ffi::c_void;
use core::ptr;

pub type Status = i32;

pub const STATUS_SUCCESS: Status = 0;
pub const STATUS_PENDING: Status = 0x0000_0103u32 as Status;
pub const STATUS_NOT_SUPPORTED: Status = 0xC000_00BBu32 as Status;
pub const STATUS_INVALID_PARAMETER: Status = 0xC000_000Du32 as Status;
pub const STATUS_INVALID_DEVICE_STATE: Status = 0xC000_0184u32 as Status;
pub const STATUS_INSUFFICIENT_RESOURCES: Status = 0xC000_009Au32 as Status;
pub const STATUS_INVALID_ADDRESS: Status = 0xC000_0141u32 as Status;

/// Address families and transport kinds that travel in an endpoint-creation request.
pub const AF_INET: u16 = 2;
pub const TL_TRANSPORT_STREAM: u16 = 1;
pub const TL_TRANSPORT_DATAGRAM: u16 = 2;
pub const TL_TRANSPORT_RAW: u16 = 3;

/// The internal control level, and the option bind and the local address travel through.
pub const TL_CONTROL_LEVEL_INTERNAL: u32 = 0xFFFD;
pub const TL_CONTROL_OPTION_ADDRESS: u32 = 8;

/// Why the provider stopped: a state that cannot happen unless this crate or its caller is wrong.
pub const TLP_STOP_ENDPOINT_NULL: u32 = 1;
pub const TLP_STOP_BAD_STATE: u32 = 2;

pub type RequestComplete =
    Option<unsafe extern "system" fn(*mut c_void, Status, *mut c_void, *const c_void)>;
pub type ReceiveMessages = Option<
    unsafe extern "system" fn(*mut c_void, *mut MessageIndication, u32) -> Status,
>;
pub type ClientError = Option<unsafe extern "system" fn(*mut c_void, Status)>;

#[repr(C)]
pub struct Request {
    pub complete: RequestComplete,
    pub context: *mut c_void,
    pub flags: u32,
    pub reserved: u32,
}

#[repr(C)]
pub struct EndpointRequest {
    pub header: Request,
    pub address_family: u16,
    pub socket_type: u16,
    pub protocol: u32,
    pub client_endpoint_context: *mut c_void,
    pub owning_process: *mut c_void,
    pub owning_thread: *mut c_void,
    pub security_descriptor: *mut c_void,
}

#[repr(C)]
pub struct FromEndpointRequest {
    pub header: Request,
    pub endpoint: *mut c_void,
    pub client_object_context: *mut c_void,
    pub client_dispatch: *const ClientMessageDispatch,
}

#[repr(C)]
pub struct ControlRequest {
    pub complete: RequestComplete,
    pub context: *mut c_void,
    pub flags: u32,
    pub level: u32,
    pub option: u32,
    pub reserved: u32,
    pub input_buffer: *mut c_void,
    pub input_length: u32,
    pub reserved2: u32,
    pub output_buffer: *mut c_void,
    pub output_length: u32,
    pub bytes_returned: u32,
}

#[repr(C)]
pub struct MessageIndication {
    pub next: *mut MessageIndication,
    pub data: *mut c_void,
    pub data_length: u32,
    pub flags: u32,
    pub remote_address: *mut c_void,
    pub remote_address_length: u32,
    pub control_length: u32,
    pub control: *mut c_void,
    pub provider_context: *mut c_void,
}

#[repr(C)]
pub struct SendMessagesRequest {
    pub header: Request,
    pub remote_address: *mut c_void,
    pub remote_address_length: u32,
    pub buffer_count: u32,
    pub buffer: *mut c_void,
    pub buffer_length: u32,
    pub bytes_sent: u32,
}

#[repr(C)]
pub struct ReleaseIndicationRequest {
    pub header: Request,
    pub indication_list: *mut MessageIndication,
}

#[repr(C)]
pub struct ClientMessageDispatch {
    pub error: ClientError,
    pub receive_messages: ReceiveMessages,
}

/// The size of the address that crosses this interface for AF_INET: family, port, address, zeroes.
pub const ADDRESS_SIZE: u32 = 16;

/// What an endpoint is between its creation and its close. tlprov.c owns the memory; the states
/// and the transitions belong to this crate.
#[repr(C)]
pub struct Endpoint {
    transport_kind: u16,
    protocol: u16,
    address_family: u16,
    is_message: u16,
    client_endpoint_context: *mut c_void,
    client_object_context: *mut c_void,
    client_dispatch: *const ClientMessageDispatch,
    address_file: *mut c_void,
    closing: u32,
    /// how many indications of this endpoint the client still holds
    indications_held: u32,
}

/// Reading and writing an address where it crosses the interface, field by field, so that this
/// crate copies nothing and needs no memcpy and no buffer of its own.
unsafe fn read_address(buffer: *const c_void) -> (u16, u16, u32) {
    let base = buffer as *const u8;
    (
        ptr::read_unaligned(base as *const u16),
        ptr::read_unaligned(base.add(2) as *const u16),
        ptr::read_unaligned(base.add(4) as *const u32),
    )
}

unsafe fn write_address(buffer: *mut c_void, port: u16, address: u32) {
    let base = buffer as *mut u8;
    ptr::write_unaligned(base as *mut u16, AF_INET);
    ptr::write_unaligned(base.add(2) as *mut u16, port);
    ptr::write_unaligned(base.add(4) as *mut u32, address);
    ptr::write_bytes(base.add(8), 0, 8);
}

extern "system" {
    fn TlpAllocateEndpoint() -> *mut c_void;
    fn TlpFreeEndpoint(endpoint: *mut c_void);
    fn TlpBaseDispatch() -> *const c_void;
    fn TlpMessageDispatch() -> *const c_void;
    fn TlpBindAddress(
        protocol: u16,
        raw: u8,
        local_address: u32,
        local_port: u16,
        address_file: *mut *mut c_void,
    ) -> Status;
    fn TlpQueryAddress(address_file: *mut c_void, address: *mut u32, port: *mut u16) -> Status;
    fn TlpSendDatagram(
        address_file: *mut c_void,
        remote_address: u32,
        remote_port: u16,
        buffer: *mut c_void,
        buffer_length: u32,
        bytes_sent: *mut u32,
    ) -> Status;
    fn TlpCloseAddress(address_file: *mut c_void);
    fn TlpAttachAddress(address_file: *mut c_void, endpoint: *mut c_void);
    fn TlpBuildIndication(
        data: *mut c_void,
        data_length: u32,
        remote_address: u32,
        remote_port: u16,
        endpoint: *mut c_void,
    ) -> *mut MessageIndication;
    fn TlpFreeIndication(indication: *mut MessageIndication);
    fn TlpFatalStop(reason: u32);
}

/// Completing a request: the one place that calls back into the client.
unsafe fn complete(
    complete_routine: RequestComplete,
    context: *mut c_void,
    status: Status,
    handle: *mut c_void,
    dispatch: *const c_void,
) -> Status {
    match complete_routine {
        Some(routine) => {
            routine(context, status, handle, dispatch);
            status
        }
        /* a request with no completion routine cannot be answered at all */
        None => STATUS_INVALID_PARAMETER,
    }
}

#[no_mangle]
pub extern "system" fn TlpEndpointSize() -> u32 {
    core::mem::size_of::<Endpoint>() as u32
}

/// The shared handler of every slot a transport does not have.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotNotSupported(_handle: *mut c_void, request: *mut c_void) -> Status {
    if request.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let header = &*(request as *const Request);
    complete(header.complete, header.context, STATUS_NOT_SUPPORTED, ptr::null_mut(), ptr::null())
}

/// QueryDispatch is the same shared default in every table.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotQueryDispatch(handle: *mut c_void, request: *mut c_void) -> Status {
    TlpSlotNotSupported(handle, request)
}

/// Slot 2: make a base endpoint. Synchronous, and the completion runs inside this call.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotEndpoint(binding: *mut c_void, request: *mut c_void) -> Status {
    if request.is_null() || binding.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let create = &mut *(request as *mut EndpointRequest);

    if create.address_family != AF_INET {
        return complete(
            create.header.complete,
            create.header.context,
            STATUS_NOT_SUPPORTED,
            ptr::null_mut(),
            ptr::null(),
        );
    }

    let memory = TlpAllocateEndpoint();
    if memory.is_null() {
        return complete(
            create.header.complete,
            create.header.context,
            STATUS_INSUFFICIENT_RESOURCES,
            ptr::null_mut(),
            ptr::null(),
        );
    }

    let endpoint = &mut *(memory as *mut Endpoint);
    endpoint.address_family = create.address_family;
    endpoint.transport_kind = create.socket_type;
    endpoint.protocol = create.protocol as u16;
    endpoint.client_endpoint_context = create.client_endpoint_context;
    endpoint.client_object_context = ptr::null_mut();
    endpoint.client_dispatch = ptr::null();
    endpoint.address_file = ptr::null_mut();
    endpoint.is_message = 0;
    endpoint.closing = 0;
    endpoint.indications_held = 0;

    complete(
        create.header.complete,
        create.header.context,
        STATUS_SUCCESS,
        memory,
        TlpBaseDispatch(),
    )
}

/// Slot 3: the datagram endpoint. The base endpoint is upgraded in place, so the same handle comes
/// back with the message dispatch.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotMessage(binding: *mut c_void, request: *mut c_void) -> Status {
    if request.is_null() || binding.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let upgrade = &mut *(request as *mut FromEndpointRequest);
    if upgrade.endpoint.is_null() {
        return complete(
            upgrade.header.complete,
            upgrade.header.context,
            STATUS_INVALID_PARAMETER,
            ptr::null_mut(),
            ptr::null(),
        );
    }

    let endpoint = &mut *(upgrade.endpoint as *mut Endpoint);
    if endpoint.transport_kind != TL_TRANSPORT_DATAGRAM && endpoint.transport_kind != TL_TRANSPORT_RAW
    {
        return complete(
            upgrade.header.complete,
            upgrade.header.context,
            STATUS_NOT_SUPPORTED,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    if endpoint.address_file.is_null() {
        /* the measured order is bind first, then the upgrade */
        return complete(
            upgrade.header.complete,
            upgrade.header.context,
            STATUS_INVALID_DEVICE_STATE,
            ptr::null_mut(),
            ptr::null(),
        );
    }

    endpoint.is_message = 1;
    endpoint.client_object_context = upgrade.client_object_context;
    endpoint.client_dispatch = upgrade.client_dispatch;
    TlpAttachAddress(endpoint.address_file, upgrade.endpoint);

    complete(
        upgrade.header.complete,
        upgrade.header.context,
        STATUS_SUCCESS,
        upgrade.endpoint,
        TlpMessageDispatch(),
    )
}

/// Endpoint slot 1: control. bind and the local address live here, at the internal level.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotControlEndpoint(
    endpoint_handle: *mut c_void,
    request: *mut c_void,
) -> Status {
    if request.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let control = &mut *(request as *mut ControlRequest);
    if endpoint_handle.is_null() {
        return complete(
            control.complete,
            control.context,
            STATUS_INVALID_PARAMETER,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    let endpoint = &mut *(endpoint_handle as *mut Endpoint);

    if control.level != TL_CONTROL_LEVEL_INTERNAL || control.option != TL_CONTROL_OPTION_ADDRESS {
        return complete(
            control.complete,
            control.context,
            STATUS_NOT_SUPPORTED,
            ptr::null_mut(),
            ptr::null(),
        );
    }

    let status = if !control.input_buffer.is_null() {
        bind(endpoint, control)
    } else if !control.output_buffer.is_null() {
        query_address(endpoint, control)
    } else {
        STATUS_INVALID_PARAMETER
    };

    complete(control.complete, control.context, status, ptr::null_mut(), ptr::null())
}

unsafe fn bind(endpoint: &mut Endpoint, control: &mut ControlRequest) -> Status {
    if (control.input_length as usize) < (ADDRESS_SIZE as usize) {
        return STATUS_INVALID_ADDRESS;
    }
    if !endpoint.address_file.is_null() {
        return STATUS_INVALID_DEVICE_STATE;
    }

    let (family, port, address) = read_address(control.input_buffer);
    if family != AF_INET {
        return STATUS_INVALID_ADDRESS;
    }

    let raw = u8::from(endpoint.transport_kind == TL_TRANSPORT_RAW);
    let mut address_file: *mut c_void = ptr::null_mut();
    let status = TlpBindAddress(endpoint.protocol, raw, address, port, &mut address_file);
    if status >= 0 {
        endpoint.address_file = address_file;
        if endpoint.is_message != 0 {
            TlpAttachAddress(address_file, endpoint as *mut Endpoint as *mut c_void);
        }
    }
    status
}

unsafe fn query_address(endpoint: &mut Endpoint, control: &mut ControlRequest) -> Status {
    if (control.output_length as usize) < (ADDRESS_SIZE as usize) {
        return STATUS_INVALID_PARAMETER;
    }
    if endpoint.address_file.is_null() {
        return STATUS_INVALID_DEVICE_STATE;
    }

    let mut address: u32 = 0;
    let mut port: u16 = 0;
    let status = TlpQueryAddress(endpoint.address_file, &mut address, &mut port);
    if status < 0 {
        return status;
    }

    write_address(control.output_buffer, port, address);
    control.bytes_returned = ADDRESS_SIZE;
    STATUS_SUCCESS
}

/// Message slot 3: send a datagram. It completes when the transport is done with it.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotSendMessages(
    endpoint_handle: *mut c_void,
    request: *mut c_void,
) -> Status {
    if request.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let send = &mut *(request as *mut SendMessagesRequest);
    if endpoint_handle.is_null() {
        return complete(
            send.header.complete,
            send.header.context,
            STATUS_INVALID_PARAMETER,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    let endpoint = &mut *(endpoint_handle as *mut Endpoint);

    if endpoint.is_message == 0 || endpoint.address_file.is_null() {
        return complete(
            send.header.complete,
            send.header.context,
            STATUS_INVALID_DEVICE_STATE,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    if send.remote_address.is_null()
        || (send.remote_address_length as usize) < (ADDRESS_SIZE as usize)
    {
        return complete(
            send.header.complete,
            send.header.context,
            STATUS_INVALID_ADDRESS,
            ptr::null_mut(),
            ptr::null(),
        );
    }

    let (family, port, address) = read_address(send.remote_address);
    if family != AF_INET {
        return complete(
            send.header.complete,
            send.header.context,
            STATUS_INVALID_ADDRESS,
            ptr::null_mut(),
            ptr::null(),
        );
    }

    let mut sent: u32 = 0;
    let status = TlpSendDatagram(
        endpoint.address_file,
        address,
        port,
        send.buffer,
        send.buffer_length,
        &mut sent,
    );
    send.bytes_sent = sent;

    complete(send.header.complete, send.header.context, status, ptr::null_mut(), ptr::null())
}

/// Slot 6: the client gives the indicated buffers back.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotReleaseIndications(
    binding: *mut c_void,
    request: *mut c_void,
) -> Status {
    if request.is_null() || binding.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let release = &mut *(request as *mut ReleaseIndicationRequest);
    let mut indication = release.indication_list;

    while !indication.is_null() {
        let next = (*indication).next;
        let endpoint_handle = (*indication).provider_context;
        if endpoint_handle.is_null() {
            TlpFatalStop(TLP_STOP_ENDPOINT_NULL);
            return STATUS_INVALID_PARAMETER;
        }
        let endpoint = &mut *(endpoint_handle as *mut Endpoint);
        endpoint.indications_held = endpoint.indications_held.wrapping_sub(1);
        TlpFreeIndication(indication);
        indication = next;
    }

    complete(
        release.header.complete,
        release.header.context,
        STATUS_SUCCESS,
        ptr::null_mut(),
        ptr::null(),
    )
}

/// Endpoint slot 0: close. Synchronous, as measured.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotCloseEndpoint(
    endpoint_handle: *mut c_void,
    request: *mut c_void,
) -> Status {
    if request.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let close = &mut *(request as *mut Request);
    if endpoint_handle.is_null() {
        return complete(
            close.complete,
            close.context,
            STATUS_INVALID_PARAMETER,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    let endpoint = &mut *(endpoint_handle as *mut Endpoint);

    endpoint.closing = 1;
    if !endpoint.address_file.is_null() {
        TlpAttachAddress(endpoint.address_file, ptr::null_mut());
        TlpCloseAddress(endpoint.address_file);
        endpoint.address_file = ptr::null_mut();
    }

    let status = complete(
        close.complete,
        close.context,
        STATUS_SUCCESS,
        ptr::null_mut(),
        ptr::null(),
    );
    TlpFreeEndpoint(endpoint_handle);
    status
}

/// A datagram has arrived: indicate it, and leave it with the client until it is given back.
#[no_mangle]
pub unsafe extern "system" fn TlpIndicate(
    endpoint_handle: *mut c_void,
    data: *mut c_void,
    data_length: u32,
    remote_address: u32,
    remote_port: u16,
) -> Status {
    if endpoint_handle.is_null() || data.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let endpoint = &mut *(endpoint_handle as *mut Endpoint);

    if endpoint.closing != 0 || endpoint.is_message == 0 {
        return STATUS_INVALID_DEVICE_STATE;
    }
    let dispatch = endpoint.client_dispatch;
    if dispatch.is_null() {
        return STATUS_INVALID_DEVICE_STATE;
    }
    let receive = match (*dispatch).receive_messages {
        Some(routine) => routine,
        None => return STATUS_INVALID_DEVICE_STATE,
    };

    let indication =
        TlpBuildIndication(data, data_length, remote_address, remote_port, endpoint_handle);
    if indication.is_null() {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    endpoint.indications_held = endpoint.indications_held.wrapping_add(1);

    let status = receive(endpoint.client_object_context, indication, 1);
    /* anything but STATUS_PENDING means the client is done with the buffers already */
    if status != STATUS_PENDING {
        endpoint.indications_held = endpoint.indications_held.wrapping_sub(1);
        TlpFreeIndication(indication);
    }
    status
}

#[cfg(not(feature = "std"))]
#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    unsafe { TlpFatalStop(TLP_STOP_BAD_STATE) };
    loop {}
}
