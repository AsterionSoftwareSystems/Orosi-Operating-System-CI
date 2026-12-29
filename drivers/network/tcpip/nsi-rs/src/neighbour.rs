//! Writes of the NSI IPv4 neighbour (ARP) table (tcpip.sys).
//!
//! Win11 26100 writes the neighbour table through NsiSetAllParameters: action 1 for
//! CreateIpNetEntry2 (an existing entry gives ERROR_OBJECT_ALREADY_EXISTS), 0 for SetIpNetEntry2,
//! 3 for DeleteIpNetEntry2 with no section, and 4 for FlushIpNetTable2, whose key is the interface
//! LUID alone. The section is the physical address (32 bytes); the interface gives its length.
//! This module decides what such a write means; the C side (nsisnap.c) applies it.
//!
//! Rules:
//! * Actions 0, 1, 3 and 4 are writes; any other action is not supported.
//! * The key is one `struct nsi_ipv4_neighbour_key` (24 bytes), or for a flush one NET_LUID.
//! * A create or a change needs the section; a delete may pass none.
//! * The interface is the LUID's NetLuidIndex, which tcpip makes the interface index; not 0.
//! * The address is a unicast IPv4 address: not 0.0.0.0, not multicast, not limited broadcast.

use crate::{STATUS_INVALID_PARAMETER, STATUS_NOT_SUPPORTED, STATUS_SUCCESS};
use core::mem::size_of;

pub const NSI_SET_DEFAULT: u32 = 0;
pub const NSI_SET_CREATE_ONLY: u32 = 1;
pub const NSI_SET_DELETE: u32 = 3;
pub const NSI_SET_FLUSH: u32 = 4;
/// IF_MAX_PHYS_ADDRESS_LENGTH
pub const PHYS_ADDRESS_LENGTH: usize = 32;

/// The key of an NSI IPv4 neighbour row (`struct nsi_ipv4_neighbour_key`, 24 bytes).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Ipv4NeighbourKey {
    pub luid: u64,
    pub luid2: u64,
    /// Network byte order.
    pub addr: u32,
    pub pad: u32,
}

/// The read-write section of an NSI neighbour row (`struct nsi_ip_neighbour_rw`, 32 bytes).
#[repr(C)]
#[derive(Clone, Copy)]
pub struct NeighbourRw {
    pub phys_addr: [u8; PHYS_ADDRESS_LENGTH],
}

/// What the C side applies (TI_IP4_NEIGHBOUR_WRITE in ifinfo.h).
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct NeighbourWrite {
    pub action: u32,
    pub if_index: u32,
    /// Network byte order; 0 for a flush.
    pub address: u32,
    pub phys_addr: [u8; PHYS_ADDRESS_LENGTH],
}

fn luid_index(luid: u64) -> u32 {
    ((luid >> 24) & 0x00ff_ffff) as u32
}

/// One address of the stack's address table: which interface it is on, the address itself and its
/// netmask, all as the stack holds them. The bitwise rules below need no byte order, so these stay
/// in network order.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct OnLinkPrefix {
    pub if_index: u32,
    pub address: u32,
    pub mask: u32,
}

/// An address no neighbour can have: the unspecified address, the loopback net and the
/// reserved class E range. The limited broadcast sits inside class E but is a neighbour.
fn is_refused(addr_be: u32) -> bool {
    let a = u32::from_be(addr_be);
    a == 0 || (a >> 24) == 127 || ((a >> 28) == 0xf && a != u32::MAX)
}

/// The hardware address a broadcast or multicast neighbour is stored with. It comes from the
/// address itself, and the one the caller gave is ignored.
fn derived_phys_addr(
    addr_be: u32,
    if_index: u32,
    prefixes: &[OnLinkPrefix],
) -> Option<[u8; PHYS_ADDRESS_LENGTH]> {
    let a = u32::from_be(addr_be);
    let mut p = [0u8; PHYS_ADDRESS_LENGTH];
    if a == u32::MAX {
        p[..6].copy_from_slice(&[0xff; 6]);
        return Some(p);
    }
    // The directed broadcast of a prefix that is on this interface. It is the prefix that counts:
    // an all-ones host part of any other prefix is an ordinary neighbour.
    // One host bit is enough: measured on Windows 11 26100, the upper address of a /31 is stored
    // with the broadcast address, as is the upper address of a /30 and of a /24. Only a /32 is
    // excluded, having no host part to be all ones. Note that this is so even on a /31, where
    // RFC 3021 gives both addresses to hosts; the measurement is what decides it, not the reading.
    for prefix in prefixes {
        if prefix.if_index == if_index
            && u32::from_be(prefix.mask) <= 0xffff_fffe
            && addr_be == (prefix.address | !prefix.mask)
        {
            p[..6].copy_from_slice(&[0xff; 6]);
            return Some(p);
        }
    }
    if (a >> 28) == 0xe {
        p[..6].copy_from_slice(&[
            0x01,
            0x00,
            0x5e,
            ((a >> 16) & 0x7f) as u8,
            ((a >> 8) & 0xff) as u8,
            (a & 0xff) as u8,
        ]);
        return Some(p);
    }
    None
}

/// A flush of the interface named by `luid`.
pub fn decide_flush(luid: u64) -> Result<NeighbourWrite, i32> {
    let if_index = luid_index(luid);
    if if_index == 0 {
        return Err(STATUS_INVALID_PARAMETER);
    }
    Ok(NeighbourWrite { action: NSI_SET_FLUSH, if_index, address: 0, phys_addr: [0; PHYS_ADDRESS_LENGTH] })
}

/// A create, change or delete of the entry named by `key`.
pub fn decide(
    action: u32,
    key: &Ipv4NeighbourKey,
    rw: Option<&NeighbourRw>,
    prefixes: &[OnLinkPrefix],
) -> Result<NeighbourWrite, i32> {
    if action != NSI_SET_DEFAULT && action != NSI_SET_CREATE_ONLY && action != NSI_SET_DELETE {
        return Err(STATUS_NOT_SUPPORTED);
    }
    let if_index = luid_index(key.luid);
    if if_index == 0 || is_refused(key.addr) {
        return Err(STATUS_INVALID_PARAMETER);
    }
    let phys_addr = match rw {
        // The derivation is made on a create and on nothing else. Measured on Windows 11 26100: a
        // write of an explicit hardware address to an entry that already exists is accepted and
        // stores the address it was given, even where that entry is a directed broadcast.
        Some(rw) if action == NSI_SET_CREATE_ONLY => {
            derived_phys_addr(key.addr, if_index, prefixes).unwrap_or(rw.phys_addr)
        }
        Some(rw) => rw.phys_addr,
        None if action == NSI_SET_DELETE => [0; PHYS_ADDRESS_LENGTH],
        None => return Err(STATUS_INVALID_PARAMETER),
    };
    Ok(NeighbourWrite { action, if_index, address: key.addr, phys_addr })
}

/// C ABI of [`decide`] and [`decide_flush`].
///
/// # Safety
/// `key` and `rw` must be readable for their sizes (`rw` may be null with `rw_size` 0), `out`
/// writable, and `prefixes` readable for `prefix_count` entries (it may be null with a count of 0).
#[no_mangle]
pub unsafe extern "C" fn tcpip_nsi_ipv4_neighbour_decide(
    action: u32,
    key: *const u8,
    key_size: u32,
    rw: *const u8,
    rw_size: u32,
    prefixes: *const OnLinkPrefix,
    prefix_count: u32,
    out: *mut NeighbourWrite,
) -> i32 {
    if key.is_null() || out.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let result = if action == NSI_SET_FLUSH {
        if key_size as usize != size_of::<u64>() || rw_size != 0 {
            return STATUS_INVALID_PARAMETER;
        }
        // SAFETY: checked non-null and sized above; unaligned reads need no alignment.
        decide_flush(unsafe { core::ptr::read_unaligned(key as *const u64) })
    } else {
        if key_size as usize != size_of::<Ipv4NeighbourKey>() {
            return STATUS_INVALID_PARAMETER;
        }
        let section = if rw_size == 0 {
            None
        } else if rw.is_null() || rw_size as usize != size_of::<NeighbourRw>() {
            return STATUS_INVALID_PARAMETER;
        } else {
            // SAFETY: as above.
            Some(unsafe { core::ptr::read_unaligned(rw as *const NeighbourRw) })
        };
        // SAFETY: as above.
        let k = unsafe { core::ptr::read_unaligned(key as *const Ipv4NeighbourKey) };
        let list = if prefix_count == 0 || prefixes.is_null() {
            &[][..]
        } else {
            // SAFETY: the caller guarantees prefix_count readable entries.
            unsafe { core::slice::from_raw_parts(prefixes, prefix_count as usize) }
        };
        decide(action, &k, section.as_ref(), list)
    };
    match result {
        Ok(w) => {
            // SAFETY: the caller guarantees out is writable.
            unsafe { *out = w };
            STATUS_SUCCESS
        }
        Err(status) => status,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// IfType 6 (ethernet), NetLuidIndex 3.
    const LUID_IF3: u64 = 0x0006_0000_0300_0000;

    fn key(addr: [u8; 4]) -> Ipv4NeighbourKey {
        Ipv4NeighbourKey { luid: LUID_IF3, luid2: LUID_IF3, addr: u32::from_ne_bytes(addr), pad: 0 }
    }

    fn rw(last: u8) -> NeighbourRw {
        let mut p = [0u8; PHYS_ADDRESS_LENGTH];
        p[..6].copy_from_slice(&[2, 0, 0, 0, 0, last]);
        NeighbourRw { phys_addr: p }
    }

    #[test]
    fn layouts_match_the_c_rows() {
        assert_eq!(size_of::<Ipv4NeighbourKey>(), 24);
        assert_eq!(size_of::<NeighbourRw>(), 32);
        assert_eq!(size_of::<NeighbourWrite>(), 44);
    }

    #[test]
    fn create_change_delete() {
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 99]), Some(&rw(0x99)), &[]).unwrap();
        assert_eq!((w.action, w.if_index, w.address.to_ne_bytes()), (1, 3, [10, 0, 2, 99]));
        assert_eq!(&w.phys_addr[..6], &[2, 0, 0, 0, 0, 0x99]);
        assert_eq!(decide(NSI_SET_DEFAULT, &key([10, 0, 2, 99]), Some(&rw(0x98)), &[]).unwrap().phys_addr[5], 0x98);
        assert_eq!(decide(NSI_SET_DELETE, &key([10, 0, 2, 99]), None, &[]).map(|w| w.action), Ok(3));
        assert_eq!(decide(NSI_SET_DEFAULT, &key([10, 0, 2, 99]), None, &[]), Err(STATUS_INVALID_PARAMETER));
        assert_eq!(decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 99]), None, &[]), Err(STATUS_INVALID_PARAMETER));
        assert_eq!(decide(2, &key([10, 0, 2, 99]), Some(&rw(1)), &[]), Err(STATUS_NOT_SUPPORTED));
    }

    #[test]
    fn addresses_that_are_not_a_neighbour() {
        let r = Some(&rw(1));
        // the unspecified address, the loopback net and the reserved class E range
        for a in [[0, 0, 0, 0], [127, 0, 0, 5], [127, 255, 255, 254], [240, 0, 0, 1], [250, 1, 1, 1]] {
            assert_eq!(decide(NSI_SET_CREATE_ONLY, &key(a), r, &[]), Err(STATUS_INVALID_PARAMETER));
        }
        let mut k = key([10, 0, 2, 99]);
        k.luid = 0x0006_0000_0000_ffff;
        assert_eq!(decide(NSI_SET_CREATE_ONLY, &k, r, &[]), Err(STATUS_INVALID_PARAMETER));
    }

    #[test]
    fn the_directed_broadcast_of_an_on_link_prefix_is_a_broadcast() {
        let r = Some(&rw(0x42));
        // 10.0.2.15/24 on interface 3, so 10.0.2.255 is its directed broadcast
        let on_if3 = [OnLinkPrefix {
            if_index: 3,
            address: u32::from_ne_bytes([10, 0, 2, 15]),
            mask: u32::from_ne_bytes([255, 255, 255, 0]),
        }];
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 255]), r, &on_if3).unwrap();
        assert_eq!(w.phys_addr[..6], [0xff; 6]);
        // the all-ones host part of a shorter prefix is an ordinary neighbour
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 255, 255]), r, &on_if3).unwrap();
        assert_eq!(w.phys_addr[5], 0x42);
        // and so is a host part that is not all ones
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 127]), r, &on_if3).unwrap();
        assert_eq!(w.phys_addr[5], 0x42);
        // the same address on an interface that does not carry the prefix is ordinary too
        let on_if9 = [OnLinkPrefix { if_index: 9, ..on_if3[0] }];
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 255]), r, &on_if9).unwrap();
        assert_eq!(w.phys_addr[5], 0x42);
        // with no addresses at all nothing is derived
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 255]), r, &[]).unwrap();
        assert_eq!(w.phys_addr[5], 0x42);
        // a /32 has no broadcast of its own
        let host = [OnLinkPrefix { mask: u32::MAX, ..on_if3[0] }];
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 16]), r, &host).unwrap();
        assert_eq!(w.phys_addr[5], 0x42);
        // one host bit is enough: the upper address of a /31 is a broadcast, as measured
        let p2p = [OnLinkPrefix {
            address: u32::from_ne_bytes([10, 0, 2, 14]),
            mask: u32::from_ne_bytes([255, 255, 255, 254]),
            ..on_if3[0]
        }];
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 15]), r, &p2p).unwrap();
        assert_eq!(w.phys_addr[..6], [0xff; 6]);
        // and the lower address of that /31 is an ordinary neighbour
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 14]), r, &p2p).unwrap();
        assert_eq!(w.phys_addr[5], 0x42);
        // the upper address of a /30 likewise
        let quad = [OnLinkPrefix {
            address: u32::from_ne_bytes([10, 0, 2, 13]),
            mask: u32::from_ne_bytes([255, 255, 255, 252]),
            ..on_if3[0]
        }];
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 15]), r, &quad).unwrap();
        assert_eq!(w.phys_addr[..6], [0xff; 6]);
    }

    #[test]
    fn a_write_to_an_existing_directed_broadcast_keeps_the_address_it_is_given() {
        // Measured on Windows 11 26100: the derivation is made on a create and on nothing else, so
        // a write of an explicit hardware address to an entry that already exists stores it.
        let r = Some(&rw(0x77));
        let on_if3 = [OnLinkPrefix {
            if_index: 3,
            address: u32::from_ne_bytes([10, 0, 2, 15]),
            mask: u32::from_ne_bytes([255, 255, 255, 0]),
        }];
        let w = decide(NSI_SET_DEFAULT, &key([10, 0, 2, 255]), r, &on_if3).unwrap();
        assert_eq!(w.phys_addr[5], 0x77);
        assert_ne!(w.phys_addr[..6], [0xff; 6]);
        // the same address created rather than written is still derived
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 255]), r, &on_if3).unwrap();
        assert_eq!(w.phys_addr[..6], [0xff; 6]);
    }

    #[test]
    fn broadcast_and_multicast_keep_their_own_hardware_address() {
        let r = Some(&rw(1));
        // the limited broadcast is taken, although it sits inside the class E range
        let w = decide(NSI_SET_CREATE_ONLY, &key([255, 255, 255, 255]), r, &[]).unwrap();
        assert_eq!(&w.phys_addr[..6], &[0xff; 6]);
        assert_eq!(w.phys_addr[6], 0);
        // a multicast address maps onto its own hardware address, the given one is ignored
        let w = decide(NSI_SET_CREATE_ONLY, &key([224, 0, 0, 5]), r, &[]).unwrap();
        assert_eq!(&w.phys_addr[..6], &[0x01, 0x00, 0x5e, 0x00, 0x00, 0x05]);
        let w = decide(NSI_SET_CREATE_ONLY, &key([239, 1, 1, 1]), r, &[]).unwrap();
        assert_eq!(&w.phys_addr[..6], &[0x01, 0x00, 0x5e, 0x01, 0x01, 0x01]);
        // only the low 23 bits reach the hardware address
        let w = decide(NSI_SET_CREATE_ONLY, &key([239, 128, 1, 1]), r, &[]).unwrap();
        assert_eq!(&w.phys_addr[..6], &[0x01, 0x00, 0x5e, 0x00, 0x01, 0x01]);
        // an ordinary address keeps the hardware address the caller gave
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 0, 2, 15]), r, &[]).unwrap();
        assert_eq!(&w.phys_addr[..6], &[2, 0, 0, 0, 0, 1]);
    }

    #[test]
    fn flush_takes_the_luid() {
        let mut w = decide_flush(LUID_IF3).unwrap();
        assert_eq!((w.action, w.if_index), (4, 3));
        let l = LUID_IF3;
        let kp = &l as *const u64 as *const u8;
        unsafe {
            assert_eq!(tcpip_nsi_ipv4_neighbour_decide(4, kp, 8, core::ptr::null(), 0, core::ptr::null(), 0, &mut w), STATUS_SUCCESS);
            assert_eq!(tcpip_nsi_ipv4_neighbour_decide(4, kp, 24, core::ptr::null(), 0, core::ptr::null(), 0, &mut w), STATUS_INVALID_PARAMETER);
        }
        assert_eq!(decide_flush(0x0006_0000_0000_0000), Err(STATUS_INVALID_PARAMETER));
    }

    #[test]
    fn c_abi_checks_sizes() {
        let k = key([10, 0, 2, 99]);
        let r = rw(5);
        let mut w = decide_flush(LUID_IF3).unwrap();
        let kp = &k as *const _ as *const u8;
        let rp = &r as *const _ as *const u8;
        unsafe {
            assert_eq!(tcpip_nsi_ipv4_neighbour_decide(1, kp, 23, rp, 32, core::ptr::null(), 0, &mut w), STATUS_INVALID_PARAMETER);
            assert_eq!(tcpip_nsi_ipv4_neighbour_decide(1, kp, 24, rp, 31, core::ptr::null(), 0, &mut w), STATUS_INVALID_PARAMETER);
            assert_eq!(tcpip_nsi_ipv4_neighbour_decide(3, kp, 24, core::ptr::null(), 0, core::ptr::null(), 0, &mut w), STATUS_SUCCESS);
            assert_eq!(w.action, 3);
            assert_eq!(tcpip_nsi_ipv4_neighbour_decide(1, kp, 24, rp, 32, core::ptr::null(), 0, &mut w), STATUS_SUCCESS);
            assert_eq!((w.action, w.phys_addr[5]), (1, 5));
        }
    }
}
