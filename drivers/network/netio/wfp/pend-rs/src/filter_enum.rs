//! Filter enumeration templates (`FwpmFilterCreateEnumHandle0`): which filters a template selects
//! by its conditions.
//!
//! WFP matches a filter when, for every field it has conditions on, at least one of the conditions
//! on that field matches: conditions on one field are ORed, different fields are ANDed. So the
//! traffic a filter (or a template) covers is, per field, the union of its conditions on that field,
//! and everything for a field it has no condition on. The two enumeration types compare those sets:
//! * `FWP_FILTER_ENUM_FULLY_CONTAINED`: the filter lies inside the template: all the traffic it
//!   covers, the template covers. For every field the template constrains, the filter constrains it
//!   too and its set on that field is inside the template's. A template without conditions covers
//!   everything, so it selects every filter.
//! * `FWP_FILTER_ENUM_OVERLAPPING`: some traffic is covered by both. For every field both
//!   constrain, the two sets meet. This includes the fully contained filters (but the empty ones).
//!
//! The direction follows the documented wording ("only filters that fully contain the enum
//! conditions", OVERLAPPING "also" returning the fully contained ones) and the name; it is to be
//! confirmed against Windows 11 26100 (wfp-callouts README, measurements to do).
//!
//! engine.c turns each condition into a `WfpEnumCond`:
//! * `KIND_INTERVAL`: a closed interval of a 128-bit key. Integers, addresses with a mask or a
//!   prefix, ranges and the ordering match types all become intervals of the field's ordered key
//!   (NOT_EQUAL becomes two). `lo > hi` is an empty interval (LESS than 0, say).
//! * `KIND_EXACT`: an EQUAL of a byte value (blob, SID, string); `FLAG_CASE_INSENSITIVE` compares
//!   ASCII letters of UTF-16 code units without case.
//! * `KIND_OPAQUE`: a match type whose set is not an interval or one value (the FLAGS_* and PREFIX
//!   types). Contained only in an identical condition; for overlap it cannot be shown disjoint from
//!   anything, so it overlaps.
//!
//! `no_std`, no heap, panic-free: bounded loops over the caller's arrays, `get` only.

/// Condition kinds.
pub const KIND_INTERVAL: u8 = 0;
pub const KIND_EXACT: u8 = 1;
pub const KIND_OPAQUE: u8 = 2;

/// `WfpEnumCond::flags`.
pub const FLAG_CASE_INSENSITIVE: u8 = 0x1;

/// `FWP_FILTER_ENUM_TYPE`.
pub const ENUM_FULLY_CONTAINED: u32 = 0;
pub const ENUM_OVERLAPPING: u32 = 1;

/// More conditions than a filter can carry here (and than any template needs).
pub const MAX_CONDITIONS: u32 = 4096;

/// One condition, as engine.c lays it out (wfp.h WFP_ENUM_COND, asserted there).
#[repr(C)]
#[derive(Clone, Copy)]
pub struct WfpEnumCond {
    /// Field index in the layer.
    pub field: u16,
    pub kind: u8,
    pub flags: u8,
    /// FWP_MATCH_TYPE, compared for `KIND_OPAQUE`.
    pub match_type: u32,
    /// Interval bounds, low 64 bits first.
    pub lo: [u64; 2],
    pub hi: [u64; 2],
    /// Value bytes for `KIND_EXACT` and `KIND_OPAQUE`.
    pub data: *const u8,
    pub len: u32,
    pub reserved: u32,
}

fn key(v: [u64; 2]) -> u128 {
    (v[0] as u128) | ((v[1] as u128) << 64)
}

fn bytes(c: &WfpEnumCond) -> &[u8] {
    if c.data.is_null() || c.len == 0 {
        &[]
    } else {
        // SAFETY: engine.c passes the value it owns, `len` bytes long, alive for the call.
        unsafe { core::slice::from_raw_parts(c.data, c.len as usize) }
    }
}

fn fold(unit: u16) -> u16 {
    if (b'A' as u16..=b'Z' as u16).contains(&unit) {
        unit + 32
    } else {
        unit
    }
}

/// Byte compare written out: a slice `==` becomes a memcmp call, which the kernel link has not.
fn equal(x: &[u8], y: &[u8]) -> bool {
    x.len() == y.len() && x.iter().zip(y.iter()).all(|(a, b)| a == b)
}

fn same_bytes(a: &WfpEnumCond, b: &WfpEnumCond, insensitive: bool) -> bool {
    let (x, y) = (bytes(a), bytes(b));
    if x.len() != y.len() {
        return false;
    }
    if !insensitive {
        return equal(x, y);
    }
    let mut i = 0usize;
    while i < x.len() {
        let (p, q) = match (x.get(i..i.wrapping_add(2)), y.get(i..i.wrapping_add(2))) {
            (Some(p), Some(q)) => (p, q),
            // an odd trailing byte: compare it as it is
            _ => return equal(x.get(i..).unwrap_or(&[]), y.get(i..).unwrap_or(&[])),
        };
        let u = fold(u16::from_le_bytes([p[0], p[1]]));
        let v = fold(u16::from_le_bytes([q[0], q[1]]));
        if u != v {
            return false;
        }
        i = i.wrapping_add(2);
    }
    true
}

fn empty(c: &WfpEnumCond) -> bool {
    c.kind == KIND_INTERVAL && key(c.lo) > key(c.hi)
}

/// Is the set of `t` inside the set of `f`, `f` one condition?
fn inside_one(t: &WfpEnumCond, f: &WfpEnumCond) -> bool {
    match (t.kind, f.kind) {
        (KIND_INTERVAL, KIND_INTERVAL) => key(f.lo) <= key(t.lo) && key(t.hi) <= key(f.hi),
        (KIND_EXACT, KIND_EXACT) => {
            // an exact match is inside a case-insensitive one with the same letters, not the reverse
            if f.flags & FLAG_CASE_INSENSITIVE != 0 {
                same_bytes(t, f, true)
            } else {
                t.flags & FLAG_CASE_INSENSITIVE == 0 && same_bytes(t, f, false)
            }
        }
        (KIND_OPAQUE, KIND_OPAQUE) => t.match_type == f.match_type && t.flags == f.flags && same_bytes(t, f, false),
        _ => false,
    }
}

/// Is the condition `t` covered by the union of `set`'s conditions on `field`?
fn covered(t: &WfpEnumCond, set: &[WfpEnumCond], field: u16) -> bool {
    if empty(t) {
        return true;
    }
    if set.iter().any(|f| f.field == field && inside_one(t, f)) {
        return true;
    }
    if t.kind != KIND_INTERVAL {
        return false;
    }
    // An interval may need several: walk from its low end, each step taking the interval that
    // reaches furthest from the current point. Every step moves past an interval's high end, so it
    // ends within set.len() steps.
    let (end, mut at) = (key(t.hi), key(t.lo));
    let mut steps = 0usize;
    while steps <= set.len() {
        let mut reach: Option<u128> = None;
        for f in set.iter() {
            if f.field == field && f.kind == KIND_INTERVAL && !empty(f) && key(f.lo) <= at && at <= key(f.hi) {
                let h = key(f.hi);
                if reach.map_or(true, |r| h > r) {
                    reach = Some(h);
                }
            }
        }
        match reach {
            None => return false,
            Some(r) if r >= end => return true,
            Some(r) => at = r.wrapping_add(1),
        }
        steps = steps.wrapping_add(1);
    }
    false
}

fn meet(a: &WfpEnumCond, b: &WfpEnumCond) -> bool {
    if empty(a) || empty(b) {
        return false;
    }
    match (a.kind, b.kind) {
        (KIND_INTERVAL, KIND_INTERVAL) => key(a.lo) <= key(b.hi) && key(b.lo) <= key(a.hi),
        (KIND_EXACT, KIND_EXACT) => {
            same_bytes(a, b, (a.flags | b.flags) & FLAG_CASE_INSENSITIVE != 0)
        }
        // an opaque set cannot be shown to miss anything
        (KIND_OPAQUE, _) | (_, KIND_OPAQUE) => true,
        // values of different kinds on one field: not the same values
        _ => false,
    }
}

fn has(set: &[WfpEnumCond], field: u16) -> bool {
    set.iter().any(|c| c.field == field)
}

/// Is the set of `sub` inside the set of `sup` (both condition lists)?
pub fn inside(sub: &[WfpEnumCond], sup: &[WfpEnumCond]) -> bool {
    for (i, s) in sup.iter().enumerate() {
        // each field once: at its first condition
        if sup.get(..i).map_or(false, |before| has(before, s.field)) {
            continue;
        }
        // `sup` constrains this field: `sub` must too, each of its conditions covered by `sup`'s
        if !has(sub, s.field) {
            return false;
        }
        if !sub.iter().filter(|c| c.field == s.field).all(|c| covered(c, sup, s.field)) {
            return false;
        }
    }
    true
}

/// Do the filter and the template cover some traffic in common?
pub fn overlaps(filter: &[WfpEnumCond], template: &[WfpEnumCond]) -> bool {
    for (i, f) in filter.iter().enumerate() {
        if filter.get(..i).map_or(false, |before| has(before, f.field)) {
            continue;
        }
        if !has(template, f.field) {
            continue;
        }
        let any = filter
            .iter()
            .filter(|a| a.field == f.field)
            .any(|a| template.iter().filter(|t| t.field == f.field).any(|t| meet(a, t)));
        if !any {
            return false;
        }
    }
    true
}

fn view<'a>(p: *const WfpEnumCond, n: u32) -> Option<&'a [WfpEnumCond]> {
    if n > MAX_CONDITIONS {
        return None;
    }
    if n == 0 {
        return Some(&[]);
    }
    if p.is_null() {
        return None;
    }
    // SAFETY: engine.c passes an array of `n` conditions alive for the call.
    Some(unsafe { core::slice::from_raw_parts(p, n as usize) })
}

/// engine.c: 1 when the template selects the filter, 0 when not, -1 for bad input (an unknown
/// enumeration type, a NULL array with a count, more than MAX_CONDITIONS).
///
/// # Safety
/// `filter` and `template` point to `nf` and `nt` conditions (or are NULL with a count of 0), and
/// each condition's `data` to its `len` bytes.
#[no_mangle]
pub unsafe extern "C" fn wfp_enum_filter_selected(
    enum_type: u32,
    filter: *const WfpEnumCond,
    nf: u32,
    template: *const WfpEnumCond,
    nt: u32,
) -> i32 {
    let (f, t) = match (view(filter, nf), view(template, nt)) {
        (Some(f), Some(t)) => (f, t),
        _ => return -1,
    };
    match enum_type {
        ENUM_FULLY_CONTAINED => inside(f, t) as i32,
        ENUM_OVERLAPPING => overlaps(f, t) as i32,
        _ => -1,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn iv(field: u16, lo: u128, hi: u128) -> WfpEnumCond {
        WfpEnumCond {
            field,
            kind: KIND_INTERVAL,
            flags: 0,
            match_type: 0,
            lo: [lo as u64, (lo >> 64) as u64],
            hi: [hi as u64, (hi >> 64) as u64],
            data: core::ptr::null(),
            len: 0,
            reserved: 0,
        }
    }

    fn ex(field: u16, v: &'static [u8], flags: u8) -> WfpEnumCond {
        WfpEnumCond { kind: KIND_EXACT, flags, data: v.as_ptr(), len: v.len() as u32, ..iv(field, 0, 0) }
    }

    fn op(field: u16, match_type: u32, v: &'static [u8]) -> WfpEnumCond {
        WfpEnumCond { kind: KIND_OPAQUE, match_type, data: v.as_ptr(), len: v.len() as u32, ..iv(field, 0, 0) }
    }

    fn sel(t: u32, f: &[WfpEnumCond], tm: &[WfpEnumCond]) -> i32 {
        unsafe { wfp_enum_filter_selected(t, f.as_ptr(), f.len() as u32, tm.as_ptr(), tm.len() as u32) }
    }

    #[test]
    fn no_conditions() {
        // a template without conditions covers everything: every filter is inside it
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[], &[]), 1);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(1, 0, 10)], &[]), 1);
        assert_eq!(sel(ENUM_OVERLAPPING, &[iv(1, 0, 10)], &[]), 1);
        // a filter without conditions covers everything: inside no template that constrains a field
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[], &[iv(1, 5, 5)]), 0);
        assert_eq!(sel(ENUM_OVERLAPPING, &[], &[iv(1, 5, 5)]), 1);
    }

    #[test]
    fn intervals() {
        let port = [iv(3, 47400, 47400)];
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &port, &[iv(3, 47000, 48000)]), 1);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 47000, 48000)], &port), 0);
        assert_eq!(sel(ENUM_OVERLAPPING, &port, &[iv(3, 47000, 48000)]), 1);
        assert_eq!(sel(ENUM_OVERLAPPING, &port, &[iv(3, 1, 100)]), 0);
        // touching ends meet
        assert_eq!(sel(ENUM_OVERLAPPING, &[iv(3, 10, 20)], &[iv(3, 20, 30)]), 1);
        assert_eq!(sel(ENUM_OVERLAPPING, &[iv(3, 10, 19)], &[iv(3, 20, 30)]), 0);
    }

    #[test]
    fn union_of_one_field() {
        // two template conditions on one field (ORed) together cover the filter's interval
        let t = [iv(3, 0, 99), iv(3, 100, 200)];
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 50, 150)], &t), 1);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 50, 201)], &t), 0);
        // a gap
        let g = [iv(3, 0, 98), iv(3, 100, 200)];
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 50, 150)], &g), 0);
        // every filter condition on the field must be covered
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 5, 5), iv(3, 300, 300)], &t), 0);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 5, 5), iv(3, 150, 150)], &t), 1);
        // overlap: any pair meets
        assert_eq!(sel(ENUM_OVERLAPPING, &g, &[iv(3, 99, 99), iv(3, 150, 150)]), 1);
        assert_eq!(sel(ENUM_OVERLAPPING, &g, &[iv(3, 99, 99)]), 0);
        // the full 128-bit range, walked without overflow
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 0, u128::MAX)], &[iv(3, 0, u128::MAX)]), 1);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 0, u128::MAX)], &[iv(3, 0, 7), iv(3, 8, u128::MAX)]), 1);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 0, u128::MAX)], &[iv(3, 0, 7), iv(3, 9, u128::MAX)]), 0);
    }

    #[test]
    fn fields_are_anded() {
        // the filter constrains port and address, the template only the port: the filter is inside
        let f = [iv(3, 80, 80), iv(1, 0x0a000000, 0x0affffff)];
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &f, &[iv(3, 80, 80)]), 1);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &f, &[iv(3, 80, 80), iv(1, 0x0a000001, 0x0a000001)]), 0);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &f, &[iv(3, 0, 100), iv(1, 0x0a000000, 0x0affffff)]), 1);
        assert_eq!(sel(ENUM_OVERLAPPING, &f, &[iv(3, 80, 80)]), 1);
        assert_eq!(sel(ENUM_OVERLAPPING, &f, &[iv(3, 80, 80), iv(1, 0x0b000001, 0x0b000001)]), 0);
        // a template field the filter does not constrain: the filter reaches outside it
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 80, 80)], &[iv(3, 0, 100), iv(9, 1, 1)]), 0);
        assert_eq!(sel(ENUM_OVERLAPPING, &[iv(3, 80, 80)], &[iv(3, 0, 100), iv(9, 1, 1)]), 1);
    }

    #[test]
    fn empty_intervals() {
        // LESS than 0: no value; inside anything, overlapping nothing
        let none = iv(3, 1, 0);
        assert_eq!(sel(ENUM_OVERLAPPING, &[none], &[iv(3, 0, u128::MAX)]), 0);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[none], &[iv(3, 5, 5)]), 1);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[iv(3, 5, 5)], &[none]), 0);
    }

    #[test]
    fn exact_values() {
        static A: [u8; 4] = [b'a', 0, b'B', 0];
        static A2: [u8; 4] = [b'A', 0, b'b', 0];
        static C: [u8; 3] = [1, 2, 3];
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[ex(2, &A, 0)], &[ex(2, &A, 0)]), 1);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[ex(2, &A, 0)], &[ex(2, &A2, 0)]), 0);
        // an exact value is inside a case-insensitive one with the same letters, not the reverse
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[ex(2, &A2, 0)], &[ex(2, &A, FLAG_CASE_INSENSITIVE)]), 1);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[ex(2, &A2, FLAG_CASE_INSENSITIVE)], &[ex(2, &A, 0)]), 0);
        assert_eq!(sel(ENUM_OVERLAPPING, &[ex(2, &A, 0)], &[ex(2, &A2, FLAG_CASE_INSENSITIVE)]), 1);
        assert_eq!(sel(ENUM_OVERLAPPING, &[ex(2, &A, 0)], &[ex(2, &C, 0)]), 0);
        // an exact value and an interval on one field are different values
        assert_eq!(sel(ENUM_OVERLAPPING, &[ex(2, &C, 0)], &[iv(2, 0, u128::MAX)]), 0);
    }

    #[test]
    fn opaque_values() {
        static M: [u8; 4] = [4, 0, 0, 0];
        static N: [u8; 4] = [8, 0, 0, 0];
        const ALL_SET: u32 = 7;
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[op(5, ALL_SET, &M)], &[op(5, ALL_SET, &M)]), 1);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[op(5, ALL_SET, &M)], &[op(5, ALL_SET, &N)]), 0);
        assert_eq!(sel(ENUM_FULLY_CONTAINED, &[op(5, ALL_SET, &M)], &[op(5, ALL_SET + 1, &M)]), 0);
        assert_eq!(sel(ENUM_OVERLAPPING, &[op(5, ALL_SET, &M)], &[op(5, ALL_SET, &N)]), 1);
        assert_eq!(sel(ENUM_OVERLAPPING, &[op(5, ALL_SET, &M)], &[iv(5, 1, 1)]), 1);
    }

    #[test]
    fn bad_input() {
        let one = [iv(1, 1, 1)];
        unsafe {
            assert_eq!(wfp_enum_filter_selected(2, one.as_ptr(), 1, one.as_ptr(), 1), -1);
            assert_eq!(wfp_enum_filter_selected(0, core::ptr::null(), 1, one.as_ptr(), 1), -1);
            assert_eq!(wfp_enum_filter_selected(0, one.as_ptr(), MAX_CONDITIONS + 1, one.as_ptr(), 1), -1);
            assert_eq!(wfp_enum_filter_selected(0, core::ptr::null(), 0, core::ptr::null(), 0), 1);
        }
    }

    #[test]
    #[cfg(target_pointer_width = "64")]
    fn layout() {
        assert_eq!(core::mem::size_of::<WfpEnumCond>(), 56);
        assert_eq!(core::mem::offset_of!(WfpEnumCond, lo), 8);
        assert_eq!(core::mem::offset_of!(WfpEnumCond, hi), 24);
        assert_eq!(core::mem::offset_of!(WfpEnumCond, data), 40);
        assert_eq!(core::mem::offset_of!(WfpEnumCond, len), 48);
    }
}
