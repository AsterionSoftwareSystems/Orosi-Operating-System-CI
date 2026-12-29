//! Writes of the NSI IPv4 forward (route) table (tcpip.sys).
//!
//! NsiSetAllParameters names a route by its key and passes the route's read-write section. Win11
//! 26100 uses action 1 for CreateIpForwardEntry2, 0 for SetIpForwardEntry2 and 3 for
//! DeleteIpForwardEntry2; a delete passes no section. This module decides what such a write means.
//! The C side (nsiprov.c, router.c) looks the route up and applies it.
//!
//! Rules:
//! * Actions 0 (set), 1 (create) and 3 (delete) are writes; any other action is not supported.
//! * The key is one `struct nsi_ipv4_forward_key`. The section is one `struct nsi_ip_forward_rw`;
//!   a delete may pass none.
//! * The prefix is at most 32 bits long and has no bits set past its length.
//! * The interface is named by the LUID's NetLuidIndex, which tcpip assigns equal to the interface
//!   index (as the interface table rows do); it must not be 0.
//! * A metric of 0xffffffff leaves the metric of an existing route alone; a create needs a metric.
//! * A valid lifetime of 0xffffffff is infinite.

use crate::{STATUS_INVALID_PARAMETER, STATUS_NOT_SUPPORTED, STATUS_SUCCESS};
use core::mem::size_of;

/// NsiSetDefault: change an existing route.
pub const NSI_SET_DEFAULT: u32 = 0;
/// NsiSetCreateOnly: add a route that does not exist yet.
pub const NSI_SET_CREATE_ONLY: u32 = 1;
/// NsiSetDelete: remove a route.
pub const NSI_SET_DELETE: u32 = 3;
/// "Unchanged" / "infinite".
pub const UNSPECIFIED: u32 = 0xffff_ffff;

/// The key of an NSI IPv4 forward row (`struct nsi_ipv4_forward_key`, 48 bytes).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Ipv4ForwardKey {
    pub unk: u32,
    /// Network byte order.
    pub prefix: u32,
    pub prefix_len: u8,
    pub unk2: [u8; 3],
    pub unk3: [u32; 3],
    pub luid: u64,
    pub luid2: u64,
    /// Network byte order; 0 for an on-link route.
    pub next_hop: u32,
    pub pad: u32,
}

/// The read-write section of an NSI forward row (`struct nsi_ip_forward_rw`, 32 bytes).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct ForwardRw {
    pub site_prefix_len: u32,
    pub valid_lifetime: u32,
    pub preferred_lifetime: u32,
    pub metric: u32,
    pub protocol: u32,
    pub loopback: u8,
    pub autoconf: u8,
    pub publish: u8,
    pub immortal: u8,
    pub unk: [u8; 4],
    pub unk2: u32,
}

/// What the C side applies (TI_IP4_ROUTE_WRITE in ifinfo.h). Addresses in network byte order.
#[repr(C)]
#[derive(Clone, Copy, Default, PartialEq, Eq, Debug)]
pub struct RouteWrite {
    pub action: u32,
    pub if_index: u32,
    pub destination: u32,
    pub mask: u32,
    pub next_hop: u32,
    pub metric: u32,
    pub valid_lifetime: u32,
    pub metric_present: u8,
    pub reserved: [u8; 3],
}

/// The mask of a prefix length of at most 32, in network byte order.
fn mask_of(len: u8) -> u32 {
    let host = if len == 0 { 0 } else { u32::MAX << (32 - u32::from(len)) };
    host.to_be()
}

/// The NetLuidIndex of a NET_LUID (bits 24..48), which tcpip makes the interface index.
fn luid_index(luid: u64) -> u32 {
    ((luid >> 24) & 0x00ff_ffff) as u32
}

/// Decides what a write of `key` with `rw` (absent for a delete without a section) means.
pub fn decide(action: u32, key: &Ipv4ForwardKey, rw: Option<&ForwardRw>) -> Result<RouteWrite, i32> {
    if action != NSI_SET_DEFAULT && action != NSI_SET_CREATE_ONLY && action != NSI_SET_DELETE {
        return Err(STATUS_NOT_SUPPORTED);
    }
    if rw.is_none() && action != NSI_SET_DELETE {
        return Err(STATUS_INVALID_PARAMETER);
    }
    if key.prefix_len > 32 {
        return Err(STATUS_INVALID_PARAMETER);
    }
    let mask = mask_of(key.prefix_len);
    if key.prefix & !mask != 0 {
        return Err(STATUS_INVALID_PARAMETER);
    }
    let if_index = luid_index(key.luid);
    if if_index == 0 {
        return Err(STATUS_INVALID_PARAMETER);
    }
    let mut w = RouteWrite {
        action,
        if_index,
        destination: key.prefix,
        mask,
        next_hop: key.next_hop,
        metric: 0,
        valid_lifetime: UNSPECIFIED,
        metric_present: 0,
        reserved: [0; 3],
    };
    if action != NSI_SET_DELETE {
        if let Some(rw) = rw {
            if rw.metric != UNSPECIFIED {
                w.metric = rw.metric;
                w.metric_present = 1;
            } else if action == NSI_SET_CREATE_ONLY {
                return Err(STATUS_INVALID_PARAMETER);
            }
            // A route cannot be preferred for longer than it is valid
            if rw.preferred_lifetime > rw.valid_lifetime {
                return Err(STATUS_INVALID_PARAMETER);
            }
            w.valid_lifetime = rw.valid_lifetime;
        }
    }
    Ok(w)
}

/// C ABI of [`decide`]. `key` points to `key_size` bytes, `rw` to `rw_size` bytes (it may be null
/// with `rw_size` 0); `out` receives the write on success.
///
/// # Safety
/// `key` and `rw` must be readable for their sizes, `out` writable.
#[no_mangle]
pub unsafe extern "C" fn tcpip_nsi_ipv4_forward_decide(
    action: u32,
    key: *const u8,
    key_size: u32,
    rw: *const u8,
    rw_size: u32,
    out: *mut RouteWrite,
) -> i32 {
    if key.is_null() || out.is_null() || key_size as usize != size_of::<Ipv4ForwardKey>() {
        return STATUS_INVALID_PARAMETER;
    }
    let section = if rw_size == 0 {
        None
    } else if rw.is_null() || rw_size as usize != size_of::<ForwardRw>() {
        return STATUS_INVALID_PARAMETER;
    } else {
        // SAFETY: checked non-null and sized above; unaligned reads need no alignment.
        Some(unsafe { core::ptr::read_unaligned(rw as *const ForwardRw) })
    };
    // SAFETY: as above.
    let k = unsafe { core::ptr::read_unaligned(key as *const Ipv4ForwardKey) };
    match decide(action, &k, section.as_ref()) {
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
    use core::mem::offset_of;

    /// IfType 6 (ethernet), NetLuidIndex 3.
    const LUID_IF3: u64 = 0x0006_0000_0300_0000;

    fn key(prefix: [u8; 4], len: u8, hop: [u8; 4]) -> Ipv4ForwardKey {
        Ipv4ForwardKey {
            prefix: u32::from_ne_bytes(prefix),
            prefix_len: len,
            luid: LUID_IF3,
            luid2: LUID_IF3,
            next_hop: u32::from_ne_bytes(hop),
            ..Default::default()
        }
    }

    fn rw(metric: u32) -> ForwardRw {
        ForwardRw { valid_lifetime: UNSPECIFIED, preferred_lifetime: UNSPECIFIED, metric, ..Default::default() }
    }

    #[test]
    fn lifetimes_are_checked_against_each_other() {
        // a route that is valid for less time than it is preferred is refused
        let mut r = rw(7);
        r.valid_lifetime = 0;
        r.preferred_lifetime = UNSPECIFIED;
        assert_eq!(decide(NSI_SET_CREATE_ONLY, &key([10, 216, 0, 0], 16, [10, 0, 2, 2]), Some(&r)), Err(STATUS_INVALID_PARAMETER));
        r.valid_lifetime = 5;
        r.preferred_lifetime = 10;
        assert_eq!(decide(NSI_SET_CREATE_ONLY, &key([10, 216, 0, 0], 16, [10, 0, 2, 2]), Some(&r)), Err(STATUS_INVALID_PARAMETER));
        // equal lifetimes are taken, and a lifetime of 0 does not expire the route
        r.valid_lifetime = 0;
        r.preferred_lifetime = 0;
        assert_eq!(decide(NSI_SET_CREATE_ONLY, &key([10, 216, 0, 0], 16, [10, 0, 2, 2]), Some(&r)).map(|w| w.valid_lifetime), Ok(0));
        r.valid_lifetime = 600;
        r.preferred_lifetime = 300;
        assert_eq!(decide(NSI_SET_CREATE_ONLY, &key([10, 216, 0, 0], 16, [10, 0, 2, 2]), Some(&r)).map(|w| w.valid_lifetime), Ok(600));
    }

    #[test]
    fn layouts_match_the_c_rows() {
        assert_eq!(size_of::<Ipv4ForwardKey>(), 48);
        assert_eq!(size_of::<ForwardRw>(), 32);
        assert_eq!(size_of::<RouteWrite>(), 32);
        assert_eq!(offset_of!(Ipv4ForwardKey, prefix_len), 8);
        assert_eq!(offset_of!(Ipv4ForwardKey, luid), 24);
        assert_eq!(offset_of!(Ipv4ForwardKey, next_hop), 40);
        assert_eq!(offset_of!(ForwardRw, metric), 12);
        assert_eq!(offset_of!(ForwardRw, loopback), 20);
    }

    #[test]
    fn create_names_prefix_mask_hop_and_interface() {
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 213, 0, 0], 16, [10, 0, 2, 2]), Some(&rw(41))).unwrap();
        assert_eq!(w.action, 1);
        assert_eq!(w.if_index, 3);
        assert_eq!(w.destination.to_ne_bytes(), [10, 213, 0, 0]);
        assert_eq!(w.mask.to_ne_bytes(), [255, 255, 0, 0]);
        assert_eq!(w.next_hop.to_ne_bytes(), [10, 0, 2, 2]);
        assert_eq!((w.metric, w.metric_present, w.valid_lifetime), (41, 1, UNSPECIFIED));
    }

    #[test]
    fn prefix_lengths_0_and_32() {
        let w = decide(NSI_SET_CREATE_ONLY, &key([0; 4], 0, [10, 0, 2, 2]), Some(&rw(1))).unwrap();
        assert_eq!(w.mask, 0);
        let w = decide(NSI_SET_CREATE_ONLY, &key([10, 1, 2, 3], 32, [0; 4]), Some(&rw(1))).unwrap();
        assert_eq!(w.mask, u32::MAX);
    }

    #[test]
    fn bad_prefixes_are_refused() {
        let r = Some(&rw(1));
        assert_eq!(decide(1, &key([10, 213, 0, 1], 16, [0; 4]), r), Err(STATUS_INVALID_PARAMETER));
        assert_eq!(decide(1, &key([10, 0, 0, 0], 33, [0; 4]), r), Err(STATUS_INVALID_PARAMETER));
        let mut k = key([10, 0, 0, 0], 8, [0; 4]);
        k.luid = 0x0006_0000_0000_ffff;
        assert_eq!(decide(1, &k, r), Err(STATUS_INVALID_PARAMETER));
    }

    #[test]
    fn actions() {
        let k = key([10, 0, 0, 0], 8, [0; 4]);
        assert_eq!(decide(2, &k, Some(&rw(1))), Err(STATUS_NOT_SUPPORTED));
        assert_eq!(decide(4, &k, Some(&rw(1))), Err(STATUS_NOT_SUPPORTED));
        assert_eq!(decide(NSI_SET_DELETE, &k, None).map(|w| w.action), Ok(3));
        assert_eq!(decide(NSI_SET_DEFAULT, &k, None), Err(STATUS_INVALID_PARAMETER));
        assert_eq!(decide(NSI_SET_CREATE_ONLY, &k, None), Err(STATUS_INVALID_PARAMETER));
    }

    #[test]
    fn metric_unspecified() {
        let k = key([10, 0, 0, 0], 8, [0; 4]);
        assert_eq!(decide(NSI_SET_CREATE_ONLY, &k, Some(&rw(UNSPECIFIED))), Err(STATUS_INVALID_PARAMETER));
        let w = decide(NSI_SET_DEFAULT, &k, Some(&rw(UNSPECIFIED))).unwrap();
        assert_eq!(w.metric_present, 0);
        let mut r = rw(7);
        r.valid_lifetime = 600;
        r.preferred_lifetime = 300;
        let w = decide(NSI_SET_DEFAULT, &k, Some(&r)).unwrap();
        assert_eq!((w.metric, w.metric_present, w.valid_lifetime), (7, 1, 600));
    }

    #[test]
    fn c_abi_checks_sizes() {
        let k = key([10, 0, 0, 0], 8, [0; 4]);
        let r = rw(5);
        let mut w = RouteWrite::default();
        let kp = &k as *const _ as *const u8;
        let rp = &r as *const _ as *const u8;
        unsafe {
            assert_eq!(tcpip_nsi_ipv4_forward_decide(1, kp, 47, rp, 32, &mut w), STATUS_INVALID_PARAMETER);
            assert_eq!(tcpip_nsi_ipv4_forward_decide(1, kp, 48, rp, 28, &mut w), STATUS_INVALID_PARAMETER);
            assert_eq!(tcpip_nsi_ipv4_forward_decide(1, kp, 48, core::ptr::null(), 32, &mut w), STATUS_INVALID_PARAMETER);
            assert_eq!(tcpip_nsi_ipv4_forward_decide(3, kp, 48, core::ptr::null(), 0, &mut w), STATUS_SUCCESS);
            assert_eq!(w.action, 3);
            assert_eq!(tcpip_nsi_ipv4_forward_decide(1, kp, 48, rp, 32, &mut w), STATUS_SUCCESS);
            assert_eq!((w.action, w.metric), (1, 5));
        }
    }
}
