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
/// The flag that tells a listen request apart from a connect one, as measured.
pub const TL_REQUEST_FLAG_LISTEN: u32 = 0x8000_0001;

/// What an object of this provider is. A base endpoint owns the address file; a listener and a
/// connection are derived from one and own a connection of the transport instead.
pub const TLP_OBJECT_BASE: u32 = 0;
pub const TLP_OBJECT_LISTENER: u32 = 1;
pub const TLP_OBJECT_CONNECTION: u32 = 2;

/// Which kind of indication a client is giving back: the two have different layouts, and the
/// provider's own block says which, in front of the indication it hands out.
pub const TLP_INDICATION_MESSAGE: u32 = 1;
pub const TLP_INDICATION_DATA: u32 = 2;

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

pub type ClientDisconnect = Option<unsafe extern "system" fn(*mut c_void, u32)>;
pub type ClientReceive =
    Option<unsafe extern "system" fn(*mut c_void, *mut DataIndication, u32) -> Status>;
pub type ClientSendBacklog = Option<unsafe extern "system" fn(*mut c_void, u32)>;
pub type ClientConnect =
    Option<unsafe extern "system" fn(*mut c_void, *mut ConnectIndication) -> Status>;
pub type ClientAbort = Option<unsafe extern "system" fn(*mut c_void, *mut c_void)>;

#[repr(C)]
pub struct ClientConnectionDispatch {
    pub error: ClientError,
    pub disconnect: ClientDisconnect,
    pub receive: ClientReceive,
    pub send_backlog: ClientSendBacklog,
}

#[repr(C)]
pub struct ClientListenDispatch {
    pub error: ClientError,
    pub connect: ClientConnect,
    pub inspect: ClientConnect,
    pub abort: ClientAbort,
}

#[repr(C)]
pub struct DataIndication {
    pub next: *mut DataIndication,
    pub data: *mut c_void,
    pub data_length: u32,
    pub flags: u32,
    pub provider_context: *mut c_void,
}

/// What the provider tells a listener: the connection is already made and carries its own
/// dispatch, so the client has no accept call to make; it writes back the context and the event
/// table of the new connection before it returns.
#[repr(C)]
pub struct ConnectIndication {
    pub connection: *mut c_void,
    pub dispatch: *const c_void,
    pub remote_address: *const c_void,
    pub remote_address_length: u32,
    pub flags: u32,
    pub client_object_context: *mut c_void,
    pub client_dispatch: *const c_void,
}

/// The third argument of the connect slot.
#[repr(C)]
pub struct ConnectAddress {
    pub remote_address: *const c_void,
    pub remote_address_length: u32,
    pub reserved: u32,
    pub timeout: i64,
}

/// A send on a connection. The completion that ran in the measurement is the batched one.
#[repr(C)]
pub struct SendRequest {
    pub header: Request,
    pub batch_complete: RequestComplete,
    pub batch_context: *mut c_void,
    pub buffer: *mut c_void,
    pub buffer_length: u32,
    pub bytes_sent: u32,
}

#[repr(C)]
pub struct DisconnectRequest {
    pub header: Request,
    pub timeout: i64,
    pub linger: i64,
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
    /// which kind of object this is: a base endpoint, a listener, or a connection
    object_kind: u32,
    /// set once a connection is usable, which is when its connect or its accept finished
    connected: u32,
    /// the connection of the transport underneath a listener or a connection
    connection: *mut c_void,
    /// the event table of the client, by the kind of object this is
    client_listen_dispatch: *const ClientListenDispatch,
    client_connection_dispatch: *const ClientConnectionDispatch,
    /// the request being answered later: a connect, or a disconnect. Only one of the two can be
    /// outstanding on an object, because a connection that is connecting is not yet usable and a
    /// connection that is shutting down is no longer connecting.
    pending_complete: RequestComplete,
    pending_context: *mut c_void,
    /// how many calls into the transport are outstanding on this object. The transport answers a
    /// call of its own accord when a connection closes, so an object that is closed while a call
    /// of its is still out there is freed by the last answer instead of by the close.
    outstanding: u32,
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
    fn TlpListenerDispatch() -> *const c_void;
    fn TlpConnectionDispatch() -> *const c_void;
    fn TlpCreateConnection(
        address_file: *mut c_void,
        context: *mut c_void,
        connection: *mut *mut c_void,
    ) -> Status;
    fn TlpCloseConnection(connection: *mut c_void);
    fn TlpSetConnectionContext(connection: *mut c_void, context: *mut c_void);
    fn TlpQueryConnectionAddress(
        connection: *mut c_void,
        remote: u8,
        address: *mut u32,
        port: *mut u16,
    ) -> Status;
    fn TlpListenConnection(connection: *mut c_void) -> Status;
    fn TlpAcceptConnection(
        connection: *mut c_void,
        listener_endpoint: *mut c_void,
        address_file: *mut c_void,
    ) -> Status;
    fn TlpConnectConnection(
        connection: *mut c_void,
        remote_address: u32,
        remote_port: u16,
        endpoint: *mut c_void,
    ) -> Status;
    fn TlpSendStream(
        connection: *mut c_void,
        buffer: *mut c_void,
        buffer_length: u32,
        request: *mut c_void,
        bytes_sent: *mut u32,
    ) -> Status;
    fn TlpReceiveStream(connection: *mut c_void, endpoint: *mut c_void) -> Status;
    fn TlpDisconnectStream(connection: *mut c_void, endpoint: *mut c_void) -> Status;
    fn TlpBuildDataIndication(
        data: *mut c_void,
        data_length: u32,
        endpoint: *mut c_void,
    ) -> *mut DataIndication;
    fn TlpFreeDataIndication(indication: *mut DataIndication);
    fn TlpIndicationKind(indication: *mut c_void) -> u32;
}

/// Whether a status of the transport is a success, as the kernel reads one.
fn succeeded(status: Status) -> bool {
    status >= 0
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
    endpoint.object_kind = TLP_OBJECT_BASE;
    endpoint.connected = 0;
    endpoint.connection = ptr::null_mut();
    endpoint.client_listen_dispatch = ptr::null();
    endpoint.client_connection_dispatch = ptr::null();
    endpoint.pending_complete = None;
    endpoint.pending_context = ptr::null_mut();
    endpoint.outstanding = 0;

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
        /* the two kinds of indication have different layouts, and only the provider's own block
         * in front of one says which it is */
        let data_kind = TlpIndicationKind(indication as *mut c_void) == TLP_INDICATION_DATA;
        let next: *mut MessageIndication;
        let endpoint_handle: *mut c_void;
        if data_kind {
            let data = indication as *mut DataIndication;
            next = (*data).next as *mut MessageIndication;
            endpoint_handle = (*data).provider_context;
        } else {
            next = (*indication).next;
            endpoint_handle = (*indication).provider_context;
        }
        if endpoint_handle.is_null() {
            TlpFatalStop(TLP_STOP_ENDPOINT_NULL);
            return STATUS_INVALID_PARAMETER;
        }
        let endpoint = &mut *(endpoint_handle as *mut Endpoint);
        endpoint.indications_held = endpoint.indications_held.wrapping_sub(1);
        if data_kind {
            TlpFreeDataIndication(indication as *mut DataIndication);
        } else {
            TlpFreeIndication(indication);
        }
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
    if endpoint.object_kind != TLP_OBJECT_BASE {
        /* the address file belongs to the base endpoint this object was derived from, and it
         * outlives the object; the connection of the transport is this object's own */
        endpoint.address_file = ptr::null_mut();
        if !endpoint.connection.is_null() {
            let connection = endpoint.connection;
            endpoint.connection = ptr::null_mut();
            /* closing the connection answers every call still outstanding on it, which can
             * happen inside this call, so the object is held until the close is through */
            object_ref(endpoint);
            TlpCloseConnection(connection);
            let status = complete(
                close.complete,
                close.context,
                STATUS_SUCCESS,
                ptr::null_mut(),
                ptr::null(),
            );
            object_unref(endpoint_handle);
            return status;
        }

        let status = complete(
            close.complete,
            close.context,
            STATUS_SUCCESS,
            ptr::null_mut(),
            ptr::null(),
        );
        if endpoint.outstanding == 0 {
            TlpFreeEndpoint(endpoint_handle);
        }
        return status;
    }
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

/* ------------------------------------------------------------------- the stream path ---- */

/// The state every object derived from a base endpoint starts with.
unsafe fn derive_object(base: &Endpoint, kind: u32) -> *mut c_void {
    let memory = TlpAllocateEndpoint();
    if memory.is_null() {
        return memory;
    }
    let object = &mut *(memory as *mut Endpoint);
    object.transport_kind = base.transport_kind;
    object.protocol = base.protocol;
    object.address_family = base.address_family;
    object.is_message = 0;
    object.client_endpoint_context = base.client_endpoint_context;
    object.client_object_context = ptr::null_mut();
    object.client_dispatch = ptr::null();
    object.address_file = base.address_file;
    object.closing = 0;
    object.indications_held = 0;
    object.object_kind = kind;
    object.connected = 0;
    object.connection = ptr::null_mut();
    object.client_listen_dispatch = ptr::null();
    object.client_connection_dispatch = ptr::null();
    object.pending_complete = None;
    object.pending_context = ptr::null_mut();
    object.outstanding = 0;
    memory
}

/// One more call into the transport is outstanding on this object.
unsafe fn object_ref(object: &mut Endpoint) {
    object.outstanding = object.outstanding.wrapping_add(1);
}

/// One fewer, and the object goes away here if a close was waiting for it.
unsafe fn object_unref(handle: *mut c_void) {
    let object = &mut *(handle as *mut Endpoint);

    if object.outstanding == 0 {
        TlpFatalStop(TLP_STOP_BAD_STATE);
        return;
    }
    object.outstanding -= 1;
    if object.outstanding == 0 && object.closing != 0 {
        TlpFreeEndpoint(handle);
    }
}

/// A base endpoint a listener or a connection can be derived from: bound, stream, not derived.
unsafe fn usable_base(endpoint: *mut c_void) -> bool {
    if endpoint.is_null() {
        return false;
    }
    let base = &*(endpoint as *const Endpoint);
    base.closing == 0
        && base.object_kind == TLP_OBJECT_BASE
        && base.transport_kind == TL_TRANSPORT_STREAM
        && !base.address_file.is_null()
}

/// Slot 4: listen. The listener is a new object with a dispatch of its own, and the base endpoint
/// it came from can be closed while it lives on, as measured.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotListen(binding: *mut c_void, request: *mut c_void) -> Status {
    if request.is_null() || binding.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let derive = &mut *(request as *mut FromEndpointRequest);

    if derive.header.flags != TL_REQUEST_FLAG_LISTEN || !usable_base(derive.endpoint) {
        return complete(
            derive.header.complete,
            derive.header.context,
            STATUS_INVALID_DEVICE_STATE,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    let base = &mut *(derive.endpoint as *mut Endpoint);

    let memory = derive_object(base, TLP_OBJECT_LISTENER);
    if memory.is_null() {
        return complete(
            derive.header.complete,
            derive.header.context,
            STATUS_INSUFFICIENT_RESOURCES,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    let listener = &mut *(memory as *mut Endpoint);
    listener.client_object_context = derive.client_object_context;
    listener.client_listen_dispatch = derive.client_dispatch as *const ClientListenDispatch;

    let mut connection: *mut c_void = ptr::null_mut();
    let mut status = TlpCreateConnection(listener.address_file, memory, &mut connection);
    if succeeded(status) {
        listener.connection = connection;
        status = TlpListenConnection(connection);
    }
    if succeeded(status) {
        /* the first peer is waited for from here on, so one that arrives before the client has
         * asked for anything is held by the transport instead of being refused */
        object_ref(listener);
        let posted = TlpAcceptConnection(connection, memory, listener.address_file);
        if posted != STATUS_PENDING && !succeeded(posted) {
            listener.outstanding -= 1;
            status = posted;
        }
    }
    if !succeeded(status) {
        if !listener.connection.is_null() {
            TlpCloseConnection(listener.connection);
        }
        TlpFreeEndpoint(memory);
        return complete(
            derive.header.complete,
            derive.header.context,
            status,
            ptr::null_mut(),
            ptr::null(),
        );
    }

    listener.connected = 1;
    complete(
        derive.header.complete,
        derive.header.context,
        STATUS_SUCCESS,
        memory,
        TlpListenerDispatch(),
    )
}

/// Slot 5: connect. The one slot with three arguments. It answers later, with the connection and
/// the dispatch of a connection.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotConnect(
    binding: *mut c_void,
    request: *mut c_void,
    address: *mut c_void,
) -> Status {
    if request.is_null() || binding.is_null() || address.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let derive = &mut *(request as *mut FromEndpointRequest);
    let remote = &*(address as *const ConnectAddress);

    if !usable_base(derive.endpoint) {
        return complete(
            derive.header.complete,
            derive.header.context,
            STATUS_INVALID_DEVICE_STATE,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    if remote.remote_address.is_null() || remote.remote_address_length < ADDRESS_SIZE {
        return complete(
            derive.header.complete,
            derive.header.context,
            STATUS_INVALID_ADDRESS,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    let (family, port, host) = read_address(remote.remote_address);
    if family != AF_INET {
        return complete(
            derive.header.complete,
            derive.header.context,
            STATUS_INVALID_ADDRESS,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    let base = &mut *(derive.endpoint as *mut Endpoint);

    let memory = derive_object(base, TLP_OBJECT_CONNECTION);
    if memory.is_null() {
        return complete(
            derive.header.complete,
            derive.header.context,
            STATUS_INSUFFICIENT_RESOURCES,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    let object = &mut *(memory as *mut Endpoint);
    object.client_object_context = derive.client_object_context;
    object.client_connection_dispatch =
        derive.client_dispatch as *const ClientConnectionDispatch;
    object.pending_complete = derive.header.complete;
    object.pending_context = derive.header.context;

    let mut connection: *mut c_void = ptr::null_mut();
    let mut status = TlpCreateConnection(object.address_file, memory, &mut connection);
    if succeeded(status) {
        object.connection = connection;
        TlpSetConnectionContext(connection, memory);
        object_ref(object);
        status = TlpConnectConnection(connection, host, port, memory);
        if status == STATUS_PENDING {
            return STATUS_PENDING;
        }
        if succeeded(status) {
            /* a connect that was answered inside the call still answers the client the same way */
            TlpStreamConnectDone(memory, status);
            return status;
        }
        object.outstanding -= 1;
    }

    if !object.connection.is_null() {
        TlpCloseConnection(object.connection);
        object.connection = ptr::null_mut();
    }
    TlpFreeEndpoint(memory);
    complete(
        derive.header.complete,
        derive.header.context,
        status,
        ptr::null_mut(),
        ptr::null(),
    )
}

/// The connect finished: the client learns of its connection now, and the provider starts reading
/// from it, because a stream client is told about data instead of asking for it.
#[no_mangle]
pub unsafe extern "system" fn TlpStreamConnectDone(endpoint_handle: *mut c_void, status: Status) {
    if endpoint_handle.is_null() {
        TlpFatalStop(TLP_STOP_ENDPOINT_NULL);
        return;
    }
    let object = &mut *(endpoint_handle as *mut Endpoint);
    if object.object_kind != TLP_OBJECT_CONNECTION {
        TlpFatalStop(TLP_STOP_BAD_STATE);
        return;
    }

    /* the client gave the connection up while it was still connecting: nothing to tell it */
    if object.closing != 0 {
        object_unref(endpoint_handle);
        return;
    }

    if !succeeded(status) {
        let pending = object.pending_complete;
        let context = object.pending_context;
        object.pending_complete = None;
        object.pending_context = ptr::null_mut();
        object.closing = 1;
        if !object.connection.is_null() {
            let connection = object.connection;
            object.connection = ptr::null_mut();
            TlpCloseConnection(connection);
        }
        complete(pending, context, status, ptr::null_mut(), ptr::null());
        object_unref(endpoint_handle);
        return;
    }

    object.connected = 1;
    complete(
        object.pending_complete,
        object.pending_context,
        STATUS_SUCCESS,
        endpoint_handle,
        TlpConnectionDispatch(),
    );
    object.pending_complete = None;
    object.pending_context = ptr::null_mut();

    /* a stream client is told about data instead of asking for it, so the reading starts here */
    if object.closing == 0 && !object.connection.is_null() {
        object_ref(object);
        let posted = TlpReceiveStream(object.connection, endpoint_handle);
        if posted != STATUS_PENDING && !succeeded(posted) {
            object.outstanding -= 1;
        }
    }
    object_unref(endpoint_handle);
}

/// A peer arrived on a listener: it is already connected, so the client is told about a connection
/// that works, takes its context and its event table, and the next peer is waited for.
#[no_mangle]
pub unsafe extern "system" fn TlpStreamAcceptDone(
    listener_handle: *mut c_void,
    status: Status,
    connection: *mut c_void,
) {
    if listener_handle.is_null() {
        TlpFatalStop(TLP_STOP_ENDPOINT_NULL);
        return;
    }
    let listener = &mut *(listener_handle as *mut Endpoint);
    if listener.object_kind != TLP_OBJECT_LISTENER {
        TlpFatalStop(TLP_STOP_BAD_STATE);
        return;
    }

    let dispatch = listener.client_listen_dispatch;
    let mut arrived = false;

    if listener.closing != 0 {
        /* the listener is gone: the peer that arrived has nobody to be told to */
        if !connection.is_null() {
            TlpCloseConnection(connection);
        }
    } else if !succeeded(status) || connection.is_null() {
        if !connection.is_null() {
            TlpCloseConnection(connection);
        }
        if !dispatch.is_null() {
            if let Some(error) = (*dispatch).error {
                error(listener.client_object_context, status);
            }
        }
        /* no further accept is posted: a listener whose accept failed is told once, and its
         * client closes it or listens again */
    } else {
        arrived = true;
    }

    if arrived {
        let memory = derive_object(listener, TLP_OBJECT_CONNECTION);
        if memory.is_null() {
            TlpCloseConnection(connection);
        } else {
            let object = &mut *(memory as *mut Endpoint);
            object.connection = connection;
            object.connected = 1;
            TlpSetConnectionContext(connection, memory);

            /* the address of the peer as a plain sockaddr, which the measured indication holds */
            let mut remote = [0u8; ADDRESS_SIZE as usize];
            let mut host: u32 = 0;
            let mut port: u16 = 0;
            if succeeded(TlpQueryConnectionAddress(connection, 1, &mut host, &mut port)) {
                write_address(remote.as_mut_ptr() as *mut c_void, port, host);
            }

            let mut indication = ConnectIndication {
                connection: memory,
                dispatch: TlpConnectionDispatch(),
                remote_address: remote.as_ptr() as *const c_void,
                remote_address_length: ADDRESS_SIZE,
                flags: 0,
                client_object_context: ptr::null_mut(),
                client_dispatch: ptr::null(),
            };

            let mut accepted = STATUS_INVALID_DEVICE_STATE;
            if !dispatch.is_null() {
                if let Some(connect) = (*dispatch).connect {
                    accepted = connect(listener.client_object_context, &mut indication);
                }
            }

            if succeeded(accepted) {
                object.client_object_context = indication.client_object_context;
                object.client_connection_dispatch =
                    indication.client_dispatch as *const ClientConnectionDispatch;
                object_ref(object);
                let posted = TlpReceiveStream(connection, memory);
                if posted != STATUS_PENDING && !succeeded(posted) {
                    object.outstanding -= 1;
                }
            } else {
                object.connection = ptr::null_mut();
                TlpFreeEndpoint(memory);
                TlpCloseConnection(connection);
            }
        }

        /* and the peer after this one */
        if listener.closing == 0 && !listener.connection.is_null() {
            object_ref(listener);
            let posted =
                TlpAcceptConnection(listener.connection, listener_handle, listener.address_file);
            if posted != STATUS_PENDING && !succeeded(posted) {
                listener.outstanding -= 1;
            }
        }
    }

    object_unref(listener_handle);
}

/// Completing a send: through the batched routine, which is the one the measured provider called.
unsafe fn complete_send(send: &mut SendRequest, status: Status) -> Status {
    match send.batch_complete {
        Some(routine) => {
            routine(send.batch_context, status, ptr::null_mut(), ptr::null());
            status
        }
        None => complete(
            send.header.complete,
            send.header.context,
            status,
            ptr::null_mut(),
            ptr::null(),
        ),
    }
}

/// Connection slot 3: send. The buffer stays the client's until the send is completed.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotSendStream(
    endpoint_handle: *mut c_void,
    request: *mut c_void,
) -> Status {
    if request.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let send = &mut *(request as *mut SendRequest);
    if endpoint_handle.is_null() {
        return complete_send(send, STATUS_INVALID_PARAMETER);
    }
    let object = &mut *(endpoint_handle as *mut Endpoint);
    if object.object_kind != TLP_OBJECT_CONNECTION
        || object.connected == 0
        || object.closing != 0
        || object.connection.is_null()
    {
        return complete_send(send, STATUS_INVALID_DEVICE_STATE);
    }
    if send.buffer.is_null() && send.buffer_length != 0 {
        return complete_send(send, STATUS_INVALID_PARAMETER);
    }

    let mut sent: u32 = 0;
    let status = TlpSendStream(
        object.connection,
        send.buffer,
        send.buffer_length,
        request,
        &mut sent,
    );
    if status == STATUS_PENDING {
        return STATUS_PENDING;
    }

    send.bytes_sent = sent;
    complete_send(send, status)
}

/// The send finished.
#[no_mangle]
pub unsafe extern "system" fn TlpStreamSendDone(
    request: *mut c_void,
    status: Status,
    count: u32,
) {
    if request.is_null() {
        TlpFatalStop(TLP_STOP_BAD_STATE);
        return;
    }
    let send = &mut *(request as *mut SendRequest);
    send.bytes_sent = count;
    complete_send(send, status);
}

/// Data arrived on a connection, or the peer shut down its sending half, which this transport
/// says by finishing a read with no bytes at all.
#[no_mangle]
pub unsafe extern "system" fn TlpStreamDataDone(
    endpoint_handle: *mut c_void,
    status: Status,
    data: *mut c_void,
    data_length: u32,
) {
    if endpoint_handle.is_null() {
        TlpFatalStop(TLP_STOP_ENDPOINT_NULL);
        return;
    }
    let object = &mut *(endpoint_handle as *mut Endpoint);
    let dispatch = object.client_connection_dispatch;

    if object.closing != 0 {
        object_unref(endpoint_handle);
        return;
    }

    if !succeeded(status) {
        if !dispatch.is_null() {
            if let Some(error) = (*dispatch).error {
                error(object.client_object_context, status);
            }
        }
        object_unref(endpoint_handle);
        return;
    }

    if data_length == 0 {
        /* this transport finishes a read with no bytes to say that the peer has shut down the
         * half it sends on, which is the graceful disconnect the client is waiting for */
        if !dispatch.is_null() {
            if let Some(disconnect) = (*dispatch).disconnect {
                disconnect(object.client_object_context, 0);
            }
        }
        object_unref(endpoint_handle);
        return;
    }

    if !dispatch.is_null() {
        if let Some(receive) = (*dispatch).receive {
            let indication = TlpBuildDataIndication(data, data_length, endpoint_handle);
            if !indication.is_null() {
                object.indications_held = object.indications_held.wrapping_add(1);
                let held = receive(object.client_object_context, indication, 0);
                /* anything but STATUS_PENDING means the client is done with the buffer already */
                if held != STATUS_PENDING {
                    object.indications_held = object.indications_held.wrapping_sub(1);
                    TlpFreeDataIndication(indication);
                }
            }
        }
    }

    /* and the next piece of the stream */
    if object.closing == 0 && !object.connection.is_null() {
        object_ref(object);
        let posted = TlpReceiveStream(object.connection, endpoint_handle);
        if posted != STATUS_PENDING && !succeeded(posted) {
            object.outstanding -= 1;
        }
    }
    object_unref(endpoint_handle);
}

/// Connection slot 5: disconnect, which is the graceful shutdown of the sending half.
#[no_mangle]
pub unsafe extern "system" fn TlpSlotDisconnect(
    endpoint_handle: *mut c_void,
    request: *mut c_void,
) -> Status {
    if request.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let shutdown = &mut *(request as *mut DisconnectRequest);
    if endpoint_handle.is_null() {
        return complete(
            shutdown.header.complete,
            shutdown.header.context,
            STATUS_INVALID_PARAMETER,
            ptr::null_mut(),
            ptr::null(),
        );
    }
    let object = &mut *(endpoint_handle as *mut Endpoint);
    if object.object_kind != TLP_OBJECT_CONNECTION
        || object.connected == 0
        || object.closing != 0
        || object.connection.is_null()
    {
        return complete(
            shutdown.header.complete,
            shutdown.header.context,
            STATUS_INVALID_DEVICE_STATE,
            ptr::null_mut(),
            ptr::null(),
        );
    }

    object.pending_complete = shutdown.header.complete;
    object.pending_context = shutdown.header.context;

    object_ref(object);
    let status = TlpDisconnectStream(object.connection, endpoint_handle);
    if status == STATUS_PENDING {
        return STATUS_PENDING;
    }

    object.outstanding -= 1;
    object.pending_complete = None;
    object.pending_context = ptr::null_mut();
    complete(
        shutdown.header.complete,
        shutdown.header.context,
        status,
        ptr::null_mut(),
        ptr::null(),
    )
}

/// The disconnect finished.
#[no_mangle]
pub unsafe extern "system" fn TlpStreamDisconnectDone(
    endpoint_handle: *mut c_void,
    status: Status,
) {
    if endpoint_handle.is_null() {
        TlpFatalStop(TLP_STOP_ENDPOINT_NULL);
        return;
    }
    let object = &mut *(endpoint_handle as *mut Endpoint);
    let pending = object.pending_complete;
    let context = object.pending_context;
    object.pending_complete = None;
    object.pending_context = ptr::null_mut();
    if object.closing == 0 {
        complete(pending, context, status, ptr::null_mut(), ptr::null());
    }
    object_unref(endpoint_handle);
}

#[cfg(not(feature = "std"))]
#[panic_handler]
fn panic(_info: &core::panic::PanicInfo) -> ! {
    unsafe { TlpFatalStop(TLP_STOP_BAD_STATE) };
    loop {}
}
