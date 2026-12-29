//! NsiSetAllParameters (nsi.c): whether a write of a row read-write section may be handed to the
//! table provider. The C side keeps the IRQL check, the provider reference and the call.
//!
//! Rules:
//! * The module must be named; a key or a section of nonzero size must be present.
//! * Only the active store (NSI_CACHE_STORE) exists; a table whose provider has no SetAll is
//!   read-only (STATUS_NOT_SUPPORTED).
//! * The key and the section must have the provider row sizes, and a write needs a section;
//!   a delete (3) and SetTcpEntry's DELETE_TCB (2) come without one. A flush (4) names an
//!   interface: its key is a NET_LUID (8 bytes), with no section.

use crate::{STATUS_INVALID_PARAMETER, STATUS_SUCCESS};

pub const STATUS_NOT_SUPPORTED: i32 = 0xC000_00BB_u32 as i32;
/// The active store.
pub const NSI_CACHE_STORE: u32 = 1;
/// Action 2 (SetTcpEntry with MIB_TCP_STATE_DELETE_TCB on Win11 26100): no read-write section.
pub const NSI_SET_DELETE_TCB: u32 = 2;
/// NsiSetDelete: remove the row named by the key; no read-write section.
pub const NSI_SET_DELETE: u32 = 3;
/// Action 4 (FlushIpNetTable2 on Win11 26100): the key is the interface LUID, no section.
pub const NSI_SET_FLUSH: u32 = 4;
/// The size of a NET_LUID.
pub const LUID_SIZE: u32 = 8;

/// The arguments alone, before any provider is looked up.
pub fn set_all_arguments(module_present: bool, key_present: bool, key_size: u32, rw_present: bool, rw_size: u32) -> i32 {
    if !module_present || (!key_present && key_size != 0) || (!rw_present && rw_size != 0) {
        STATUS_INVALID_PARAMETER
    } else {
        STATUS_SUCCESS
    }
}

/// The write against the provider of the table.
pub fn set_all_for_provider(
    store: u32,
    action: u32,
    provider_has_set_all: bool,
    key_size: u32,
    provider_key_size: u32,
    rw_size: u32,
    provider_rw_size: u32,
) -> i32 {
    if store != NSI_CACHE_STORE || !provider_has_set_all {
        STATUS_NOT_SUPPORTED
    } else if action == NSI_SET_FLUSH {
        if key_size == LUID_SIZE && rw_size == 0 {
            STATUS_SUCCESS
        } else {
            STATUS_INVALID_PARAMETER
        }
    } else if key_size != provider_key_size || key_size == 0 {
        STATUS_INVALID_PARAMETER
    } else if rw_size == 0 && (action == NSI_SET_DELETE || action == NSI_SET_DELETE_TCB) {
        STATUS_SUCCESS
    } else if rw_size != provider_rw_size || rw_size == 0 {
        STATUS_INVALID_PARAMETER
    } else {
        STATUS_SUCCESS
    }
}

/// C ABI of [`set_all_arguments`].
#[no_mangle]
pub extern "C" fn netio_nsi_set_all_arguments(
    module_present: u8,
    key_present: u8,
    key_size: u32,
    rw_present: u8,
    rw_size: u32,
) -> i32 {
    set_all_arguments(module_present != 0, key_present != 0, key_size, rw_present != 0, rw_size)
}

/// C ABI of [`set_all_for_provider`].
#[no_mangle]
pub extern "C" fn netio_nsi_set_all_for_provider(
    store: u32,
    action: u32,
    provider_has_set_all: u8,
    key_size: u32,
    provider_key_size: u32,
    rw_size: u32,
    provider_rw_size: u32,
) -> i32 {
    set_all_for_provider(store, action, provider_has_set_all != 0, key_size, provider_key_size, rw_size, provider_rw_size)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn arguments() {
        assert_eq!(set_all_arguments(true, true, 8, true, 240), STATUS_SUCCESS);
        assert_eq!(set_all_arguments(false, true, 8, true, 240), STATUS_INVALID_PARAMETER);
        assert_eq!(set_all_arguments(true, false, 8, true, 240), STATUS_INVALID_PARAMETER);
        assert_eq!(set_all_arguments(true, false, 0, true, 240), STATUS_SUCCESS);
        assert_eq!(set_all_arguments(true, true, 8, false, 4), STATUS_INVALID_PARAMETER);
    }

    #[test]
    fn provider() {
        assert_eq!(set_all_for_provider(1, 0, true, 8, 8, 240, 240), STATUS_SUCCESS);
        assert_eq!(set_all_for_provider(0, 0, true, 8, 8, 240, 240), STATUS_NOT_SUPPORTED);
        assert_eq!(set_all_for_provider(1, 0, false, 8, 8, 240, 240), STATUS_NOT_SUPPORTED);
        assert_eq!(set_all_for_provider(1, 0, true, 7, 8, 240, 240), STATUS_INVALID_PARAMETER);
        assert_eq!(set_all_for_provider(1, 0, true, 8, 8, 236, 240), STATUS_INVALID_PARAMETER);
        assert_eq!(set_all_for_provider(1, 0, true, 0, 0, 0, 0), STATUS_INVALID_PARAMETER);
    }

    #[test]
    fn only_a_delete_comes_without_a_section() {
        assert_eq!(set_all_for_provider(1, NSI_SET_DELETE, true, 48, 48, 0, 32), STATUS_SUCCESS);
        assert_eq!(set_all_for_provider(1, NSI_SET_DELETE, true, 48, 48, 32, 32), STATUS_SUCCESS);
        assert_eq!(set_all_for_provider(1, NSI_SET_DELETE, true, 48, 48, 16, 32), STATUS_INVALID_PARAMETER);
        assert_eq!(set_all_for_provider(1, NSI_SET_DELETE, true, 47, 48, 0, 32), STATUS_INVALID_PARAMETER);
        assert_eq!(set_all_for_provider(1, 1, true, 48, 48, 0, 32), STATUS_INVALID_PARAMETER);
        assert_eq!(set_all_for_provider(1, 0, true, 48, 48, 0, 32), STATUS_INVALID_PARAMETER);
        assert_eq!(set_all_for_provider(1, NSI_SET_DELETE_TCB, true, 56, 56, 0, 0), STATUS_SUCCESS);
    }

    #[test]
    fn a_flush_names_an_interface() {
        assert_eq!(set_all_for_provider(1, NSI_SET_FLUSH, true, 8, 24, 0, 32), STATUS_SUCCESS);
        assert_eq!(set_all_for_provider(1, NSI_SET_FLUSH, true, 24, 24, 0, 32), STATUS_INVALID_PARAMETER);
        assert_eq!(set_all_for_provider(1, NSI_SET_FLUSH, true, 8, 24, 32, 32), STATUS_INVALID_PARAMETER);
        assert_eq!(set_all_for_provider(1, NSI_SET_FLUSH, false, 8, 24, 0, 32), STATUS_NOT_SUPPORTED);
    }
}
