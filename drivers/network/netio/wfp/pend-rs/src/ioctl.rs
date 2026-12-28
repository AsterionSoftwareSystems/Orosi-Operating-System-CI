//! Validation of the input of the WFP management device (`\\.\WfpEngine`, device.c).
//!
//! The filter add request is the one variable-length input: a `WFP_IOCTL_FILTER` header, an
//! array of `WFP_IOCTL_CONDITION`, and the data of the non-scalar condition values, each named by
//! an offset and a size relative to the start of the buffer. This module checks a whole request
//! before device.c turns it into an `FWPM_FILTER0`: every count, offset and size, and the shape of
//! every value by its type. device.c then only builds pointers into a buffer that is known to hold
//! them.
//!
//! The buffer is the I/O manager's system buffer (METHOD_BUFFERED): kernel memory, a copy the
//! caller can no longer change, so checking first and using afterwards sees the same bytes. This
//! module never reads caller memory.
//!
//! The layout is read by explicit offsets from a byte slice, never through a Rust mirror of the
//! C structures, so alignment of the buffer does not matter; device.c asserts that the C layout
//! has these offsets. The rules are those of the C decoder (kept as the oracle and for builds
//! without this crate), in the same order, so both return the same status for every input.
//!
//! No heap, no indexing that can fail, checked or bounded arithmetic only: panic-free.

use crate::{STATUS_INVALID_PARAMETER, STATUS_SUCCESS};

/// `STATUS_FWP_TYPE_MISMATCH`: a value of a type a condition cannot hold.
pub const STATUS_FWP_TYPE_MISMATCH: i32 = 0xC022_0027_u32 as i32;

/// `FWP_DATA_TYPE` values (fwptypes.h).
pub const FWP_EMPTY: u32 = 0;
pub const FWP_UINT8: u32 = 1;
pub const FWP_UINT16: u32 = 2;
pub const FWP_UINT32: u32 = 3;
pub const FWP_UINT64: u32 = 4;
pub const FWP_BYTE_ARRAY16_TYPE: u32 = 11;
pub const FWP_BYTE_BLOB_TYPE: u32 = 12;
pub const FWP_SID: u32 = 13;
pub const FWP_SECURITY_DESCRIPTOR_TYPE: u32 = 14;
pub const FWP_TOKEN_ACCESS_INFORMATION_TYPE: u32 = 16;
pub const FWP_UNICODE_STRING_TYPE: u32 = 17;
pub const FWP_BYTE_ARRAY6_TYPE: u32 = 18;
pub const FWP_V4_ADDR_MASK: u32 = 0x100;
pub const FWP_V6_ADDR_MASK: u32 = 0x101;

/// `WFP_IOCTL_VALUE`: Type, Size, Offset (u32 each), 4 bytes of padding, Number (u64).
pub const VALUE_TYPE: usize = 0;
pub const VALUE_SIZE: usize = 4;
pub const VALUE_OFFSET: usize = 8;
pub const VALUE_BYTES: usize = 24;

/// `WFP_IOCTL_CONDITION`: FieldKey (GUID), MatchType, padding, Value, High.
pub const CONDITION_VALUE: usize = 24;
pub const CONDITION_HIGH: usize = 48;
pub const CONDITION_BYTES: usize = 72;

/// `WFP_IOCTL_FILTER`: five GUIDs, Flags, ActionType, WeightType, ConditionCount, Weight,
/// RawContext, HasProvider, padding, then the conditions.
pub const FILTER_CONDITION_COUNT: usize = 92;
pub const FILTER_CONDITIONS: usize = 120;

/// Sizes of the fixed-size values (fwptypes.h): `FWP_BYTE_ARRAY16`, `FWP_BYTE_ARRAY6`,
/// `FWP_V4_ADDR_AND_MASK`, `FWP_V6_ADDR_AND_MASK`.
const BYTE_ARRAY16_BYTES: u64 = 16;
const BYTE_ARRAY6_BYTES: u64 = 6;
const V4_ADDR_MASK_BYTES: u64 = 8;
const V6_ADDR_MASK_BYTES: u64 = 17;

/// A SID: revision 1, at most 15 sub-authorities (`SID_MAX_SUB_AUTHORITIES`).
const SID_REVISION: u8 = 1;
const SID_MAX_SUB_AUTHORITIES: u8 = 15;
const SID_FIXED_BYTES: u64 = 8;

fn read_u32(buffer: &[u8], at: usize) -> Option<u32> {
    let end = at.checked_add(4)?;
    let bytes: [u8; 4] = buffer.get(at..end)?.try_into().ok()?;
    Some(u32::from_le_bytes(bytes))
}

/// `RtlLengthRequiredSid` and `RtlValidSid`, as the C decoder applies them.
fn sid_is_valid(data: &[u8]) -> bool {
    let size = data.len() as u64;
    if size < SID_FIXED_BYTES {
        return false;
    }
    let (revision, count) = match (data.first(), data.get(1)) {
        (Some(&revision), Some(&count)) => (revision, count),
        _ => return false,
    };
    if size < SID_FIXED_BYTES + 4 * u64::from(count) {
        return false;
    }
    revision == SID_REVISION && count <= SID_MAX_SUB_AUTHORITIES
}

/// A NUL-terminated UTF-16 string filling the whole value.
fn string_is_valid(data: &[u8]) -> bool {
    let size = data.len();
    if size < 2 || size % 2 != 0 {
        return false;
    }
    matches!(data.get(size.wrapping_sub(2)..), Some([0, 0]))
}

/// One `WFP_IOCTL_VALUE` at `at`. A scalar carries its value in Number; any other type names
/// `Size` bytes at `Offset`, 8-aligned, inside the buffer.
fn validate_value(buffer: &[u8], at: usize) -> i32 {
    let fields = (
        at.checked_add(VALUE_TYPE).and_then(|at| read_u32(buffer, at)),
        at.checked_add(VALUE_SIZE).and_then(|at| read_u32(buffer, at)),
        at.checked_add(VALUE_OFFSET).and_then(|at| read_u32(buffer, at)),
    );
    let (kind, size, offset) = match fields {
        (Some(kind), Some(size), Some(offset)) => (kind, u64::from(size), u64::from(offset)),
        _ => return STATUS_INVALID_PARAMETER,
    };

    match kind {
        FWP_EMPTY | FWP_UINT8 | FWP_UINT16 | FWP_UINT32 | FWP_UINT64 => return STATUS_SUCCESS,
        _ => {}
    }

    let length = buffer.len() as u64;
    if offset > length || size > length.wrapping_sub(offset) || offset & 7 != 0 {
        return STATUS_INVALID_PARAMETER;
    }
    // Both within the buffer, whose length fits in usize.
    let data = match buffer.get(offset as usize..(offset + size) as usize) {
        Some(data) => data,
        None => return STATUS_INVALID_PARAMETER,
    };

    let valid = match kind {
        FWP_BYTE_ARRAY16_TYPE => size == BYTE_ARRAY16_BYTES,
        FWP_BYTE_ARRAY6_TYPE => size == BYTE_ARRAY6_BYTES,
        FWP_BYTE_BLOB_TYPE | FWP_SECURITY_DESCRIPTOR_TYPE | FWP_TOKEN_ACCESS_INFORMATION_TYPE => true,
        FWP_SID => sid_is_valid(data),
        FWP_UNICODE_STRING_TYPE => string_is_valid(data),
        FWP_V4_ADDR_MASK => size == V4_ADDR_MASK_BYTES,
        FWP_V6_ADDR_MASK => size == V6_ADDR_MASK_BYTES,
        _ => return STATUS_FWP_TYPE_MISMATCH,
    };
    if valid {
        STATUS_SUCCESS
    } else {
        STATUS_INVALID_PARAMETER
    }
}

/// A whole filter add request. The first failing check decides the status.
pub fn validate_filter(buffer: &[u8]) -> i32 {
    let length = buffer.len();
    if length < FILTER_CONDITIONS {
        return STATUS_INVALID_PARAMETER;
    }
    let count = match read_u32(buffer, FILTER_CONDITION_COUNT) {
        Some(count) => count as usize,
        None => return STATUS_INVALID_PARAMETER,
    };
    if count > length.wrapping_sub(FILTER_CONDITIONS) / CONDITION_BYTES {
        return STATUS_INVALID_PARAMETER;
    }

    let mut at = FILTER_CONDITIONS;
    for _ in 0..count {
        // Within the conditions array, which the count check keeps inside the buffer.
        let high_kind = match at.checked_add(CONDITION_HIGH).and_then(|high| read_u32(buffer, high)) {
            Some(kind) => kind,
            None => return STATUS_INVALID_PARAMETER,
        };
        let status = validate_value(buffer, at.wrapping_add(CONDITION_VALUE));
        if status != STATUS_SUCCESS {
            return status;
        }
        if high_kind != FWP_EMPTY {
            // A range: its upper end as well
            let status = validate_value(buffer, at.wrapping_add(CONDITION_HIGH));
            if status != STATUS_SUCCESS {
                return status;
            }
        }
        at = at.wrapping_add(CONDITION_BYTES);
    }
    STATUS_SUCCESS
}

/// C entry point (device.c): checks the `length` bytes of a filter add request at `buffer`.
///
/// # Safety
/// `buffer` must point to `length` readable bytes that do not change during the call (the
/// system buffer of the request).
#[no_mangle]
pub unsafe extern "C" fn wfp_ioctl_validate_filter(buffer: *const u8, length: u32) -> i32 {
    if buffer.is_null() || length as usize > isize::MAX as usize {
        return STATUS_INVALID_PARAMETER;
    }
    // SAFETY: the caller passes the system buffer and its length (see above).
    let buffer = unsafe { core::slice::from_raw_parts(buffer, length as usize) };
    validate_filter(buffer)
}

#[cfg(test)]
mod tests {
    use super::*;

    const CONDITION_FIELD_KEY: usize = 0;

    fn put_u32(buffer: &mut [u8], at: usize, value: u32) {
        buffer[at..at + 4].copy_from_slice(&value.to_le_bytes());
    }

    fn put_value(buffer: &mut [u8], at: usize, kind: u32, size: u32, offset: u32) {
        put_u32(buffer, at + VALUE_TYPE, kind);
        put_u32(buffer, at + VALUE_SIZE, size);
        put_u32(buffer, at + VALUE_OFFSET, offset);
    }

    /// A request with `count` conditions and `data` bytes after them (8-aligned start).
    fn request(count: usize, data: usize) -> Vec<u8> {
        let mut buffer = vec![0u8; FILTER_CONDITIONS + count * CONDITION_BYTES + data];
        put_u32(&mut buffer, FILTER_CONDITION_COUNT, count as u32);
        for index in 0..count {
            buffer[FILTER_CONDITIONS + index * CONDITION_BYTES + CONDITION_FIELD_KEY] = index as u8;
        }
        buffer
    }

    fn data_start(count: usize) -> usize {
        FILTER_CONDITIONS + count * CONDITION_BYTES
    }

    fn condition(index: usize) -> usize {
        FILTER_CONDITIONS + index * CONDITION_BYTES
    }

    /// One condition whose value is `kind` with the given bytes as its data.
    fn single(kind: u32, data: &[u8]) -> Vec<u8> {
        let start = data_start(1);
        let mut buffer = request(1, (data.len() + 7) & !7);
        buffer[start..start + data.len()].copy_from_slice(data);
        put_value(&mut buffer, condition(0) + CONDITION_VALUE, kind, data.len() as u32, start as u32);
        buffer
    }

    fn sid(count: u8) -> Vec<u8> {
        let mut data = vec![1, count, 0, 0, 0, 0, 0, 5];
        data.extend(std::iter::repeat(0x11).take(4 * count as usize));
        data
    }

    #[test]
    fn header_and_count() {
        assert_eq!(validate_filter(&[]), STATUS_INVALID_PARAMETER);
        assert_eq!(validate_filter(&vec![0u8; FILTER_CONDITIONS - 1]), STATUS_INVALID_PARAMETER);
        assert_eq!(validate_filter(&request(0, 0)), STATUS_SUCCESS);
        assert_eq!(validate_filter(&request(3, 0)), STATUS_SUCCESS);
        let mut buffer = request(2, 0);
        put_u32(&mut buffer, FILTER_CONDITION_COUNT, 3);
        assert_eq!(validate_filter(&buffer), STATUS_INVALID_PARAMETER);
        put_u32(&mut buffer, FILTER_CONDITION_COUNT, u32::MAX);
        assert_eq!(validate_filter(&buffer), STATUS_INVALID_PARAMETER);
        // A partial condition after the last whole one is not counted
        let mut buffer = request(1, CONDITION_BYTES - 1);
        assert_eq!(validate_filter(&buffer), STATUS_SUCCESS);
        put_u32(&mut buffer, FILTER_CONDITION_COUNT, 2);
        assert_eq!(validate_filter(&buffer), STATUS_INVALID_PARAMETER);
    }

    #[test]
    fn scalars_need_no_data() {
        for kind in [FWP_EMPTY, FWP_UINT8, FWP_UINT16, FWP_UINT32, FWP_UINT64] {
            let mut buffer = request(1, 0);
            put_value(&mut buffer, condition(0) + CONDITION_VALUE, kind, u32::MAX, u32::MAX);
            assert_eq!(validate_filter(&buffer), STATUS_SUCCESS, "type {kind}");
        }
    }

    #[test]
    fn fixed_sizes() {
        assert_eq!(validate_filter(&single(FWP_BYTE_ARRAY16_TYPE, &[7; 16])), STATUS_SUCCESS);
        assert_eq!(validate_filter(&single(FWP_BYTE_ARRAY16_TYPE, &[7; 15])), STATUS_INVALID_PARAMETER);
        assert_eq!(validate_filter(&single(FWP_BYTE_ARRAY6_TYPE, &[7; 6])), STATUS_SUCCESS);
        assert_eq!(validate_filter(&single(FWP_BYTE_ARRAY6_TYPE, &[7; 8])), STATUS_INVALID_PARAMETER);
        assert_eq!(validate_filter(&single(FWP_V4_ADDR_MASK, &[7; 8])), STATUS_SUCCESS);
        assert_eq!(validate_filter(&single(FWP_V4_ADDR_MASK, &[7; 4])), STATUS_INVALID_PARAMETER);
        assert_eq!(validate_filter(&single(FWP_V6_ADDR_MASK, &[7; 17])), STATUS_SUCCESS);
        assert_eq!(validate_filter(&single(FWP_V6_ADDR_MASK, &[7; 16])), STATUS_INVALID_PARAMETER);
    }

    #[test]
    fn blobs_take_any_size() {
        for kind in [FWP_BYTE_BLOB_TYPE, FWP_SECURITY_DESCRIPTOR_TYPE, FWP_TOKEN_ACCESS_INFORMATION_TYPE] {
            assert_eq!(validate_filter(&single(kind, &[])), STATUS_SUCCESS);
            assert_eq!(validate_filter(&single(kind, &[1, 2, 3])), STATUS_SUCCESS);
        }
    }

    #[test]
    fn sids() {
        assert_eq!(validate_filter(&single(FWP_SID, &sid(0))), STATUS_SUCCESS);
        assert_eq!(validate_filter(&single(FWP_SID, &sid(5))), STATUS_SUCCESS);
        assert_eq!(validate_filter(&single(FWP_SID, &sid(15))), STATUS_SUCCESS);
        assert_eq!(validate_filter(&single(FWP_SID, &sid(16))), STATUS_INVALID_PARAMETER);
        // Shorter than its sub-authorities, or than the fixed part
        let mut short = sid(5);
        short.truncate(short.len() - 1);
        assert_eq!(validate_filter(&single(FWP_SID, &short)), STATUS_INVALID_PARAMETER);
        assert_eq!(validate_filter(&single(FWP_SID, &[1, 0, 0, 0, 0, 0, 5])), STATUS_INVALID_PARAMETER);
        let mut revision = sid(1);
        revision[0] = 2;
        assert_eq!(validate_filter(&single(FWP_SID, &revision)), STATUS_INVALID_PARAMETER);
        // Longer than needed is accepted, as by the C decoder
        let mut long = sid(1);
        long.extend([0; 4]);
        assert_eq!(validate_filter(&single(FWP_SID, &long)), STATUS_SUCCESS);
    }

    #[test]
    fn strings() {
        assert_eq!(validate_filter(&single(FWP_UNICODE_STRING_TYPE, &[b'a', 0, 0, 0])), STATUS_SUCCESS);
        assert_eq!(validate_filter(&single(FWP_UNICODE_STRING_TYPE, &[0, 0])), STATUS_SUCCESS);
        assert_eq!(validate_filter(&single(FWP_UNICODE_STRING_TYPE, &[])), STATUS_INVALID_PARAMETER);
        assert_eq!(validate_filter(&single(FWP_UNICODE_STRING_TYPE, &[b'a', 0, b'b'])), STATUS_INVALID_PARAMETER);
        assert_eq!(validate_filter(&single(FWP_UNICODE_STRING_TYPE, &[b'a', 0, b'b', 0])), STATUS_INVALID_PARAMETER);
    }

    #[test]
    fn other_types_mismatch_after_the_bounds() {
        // INT8 .. DOUBLE, TOKEN_INFORMATION, RANGE as a value, unknown
        for kind in [5, 6, 7, 8, 9, 10, 15, 0x102, 0xFF, 0x1234] {
            assert_eq!(validate_filter(&single(kind, &[0; 8])), STATUS_FWP_TYPE_MISMATCH, "type {kind}");
            // The bounds are checked first, as by the C decoder
            let mut buffer = single(kind, &[0; 8]);
            put_u32(&mut buffer, condition(0) + CONDITION_VALUE + VALUE_OFFSET, 4);
            assert_eq!(validate_filter(&buffer), STATUS_INVALID_PARAMETER, "type {kind}");
        }
    }

    #[test]
    fn bounds_and_alignment() {
        let good = single(FWP_BYTE_BLOB_TYPE, &[1; 16]);
        let value = condition(0) + CONDITION_VALUE;
        let start = data_start(1) as u32;
        let length = good.len() as u32;
        let cases = [
            (start + 1, 8),             // misaligned
            (length, 1),                // starts at the end, not empty
            (length + 8, 0),            // starts past the end
            (start, length - start + 1),// one byte too long
            (u32::MAX & !7, 8),         // far out
            (start, u32::MAX),          // size wraps
        ];
        for (offset, size) in cases {
            let mut buffer = good.clone();
            put_u32(&mut buffer, value + VALUE_OFFSET, offset);
            put_u32(&mut buffer, value + VALUE_SIZE, size);
            assert_eq!(validate_filter(&buffer), STATUS_INVALID_PARAMETER, "offset {offset} size {size}");
        }
        // Empty at the very end, and data overlapping the header (allowed, as by the C decoder)
        let mut buffer = good.clone();
        put_u32(&mut buffer, value + VALUE_OFFSET, length);
        put_u32(&mut buffer, value + VALUE_SIZE, 0);
        assert_eq!(validate_filter(&buffer), STATUS_SUCCESS);
        let mut buffer = good;
        put_u32(&mut buffer, value + VALUE_OFFSET, 0);
        put_u32(&mut buffer, value + VALUE_SIZE, 8);
        assert_eq!(validate_filter(&buffer), STATUS_SUCCESS);
    }

    #[test]
    fn ranges_check_both_ends() {
        let mut buffer = request(1, 8);
        let start = data_start(1) as u32;
        put_value(&mut buffer, condition(0) + CONDITION_VALUE, FWP_UINT16, 0, 0);
        put_value(&mut buffer, condition(0) + CONDITION_HIGH, FWP_UINT16, 0, 0);
        assert_eq!(validate_filter(&buffer), STATUS_SUCCESS);
        put_value(&mut buffer, condition(0) + CONDITION_HIGH, FWP_V4_ADDR_MASK, 8, start + 4);
        assert_eq!(validate_filter(&buffer), STATUS_INVALID_PARAMETER);
        put_value(&mut buffer, condition(0) + CONDITION_HIGH, FWP_V4_ADDR_MASK, 8, start);
        assert_eq!(validate_filter(&buffer), STATUS_SUCCESS);
        // The low end decides first
        put_value(&mut buffer, condition(0) + CONDITION_VALUE, 5, 0, 0);
        put_value(&mut buffer, condition(0) + CONDITION_HIGH, FWP_V4_ADDR_MASK, 8, start + 4);
        assert_eq!(validate_filter(&buffer), STATUS_FWP_TYPE_MISMATCH);
    }

    #[test]
    fn a_later_condition_fails_the_request() {
        let mut buffer = request(3, 0);
        put_value(&mut buffer, condition(2) + CONDITION_VALUE, FWP_SID, 8, 0);
        // offset 0 is the header: revision byte 0, not a SID
        assert_eq!(validate_filter(&buffer), STATUS_INVALID_PARAMETER);
    }

    #[test]
    fn null_and_huge_from_c() {
        assert_eq!(unsafe { wfp_ioctl_validate_filter(core::ptr::null(), 0) }, STATUS_INVALID_PARAMETER);
        let buffer = request(0, 0);
        assert_eq!(unsafe { wfp_ioctl_validate_filter(buffer.as_ptr(), buffer.len() as u32) }, STATUS_SUCCESS);
    }

    /// Mutation fuzzing of valid requests: never a panic, and an accepted request only names
    /// data inside the buffer, with the shape its type requires.
    #[test]
    fn fuzz_mutations() {
        let mut seed: u64 = 0x2545_F491_4F6C_DD1D;
        let mut next = move || {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            seed
        };
        let kinds = [
            FWP_EMPTY, FWP_UINT8, FWP_UINT64, FWP_BYTE_ARRAY16_TYPE, FWP_BYTE_BLOB_TYPE, FWP_SID,
            FWP_SECURITY_DESCRIPTOR_TYPE, FWP_UNICODE_STRING_TYPE, FWP_BYTE_ARRAY6_TYPE,
            FWP_V4_ADDR_MASK, FWP_V6_ADDR_MASK, 5, 0x102,
        ];
        let mut accepted = 0u32;
        for _ in 0..200_000 {
            let count = (next() % 4) as usize;
            let mut buffer = request(count, 64);
            let start = data_start(count);
            for index in 0..count {
                for end in [CONDITION_VALUE, CONDITION_HIGH] {
                    let kind = kinds[(next() % kinds.len() as u64) as usize];
                    let kind = if end == CONDITION_HIGH && next() % 2 == 0 { FWP_EMPTY } else { kind };
                    let offset = (start + 8 * (next() % 8) as usize) as u32;
                    let size = (next() % 24) as u32;
                    put_value(&mut buffer, condition(index) + end, kind, size, offset);
                }
            }
            for byte in buffer[start..].iter_mut() {
                *byte = next() as u8;
            }
            // Random byte flips anywhere, and sometimes a truncated buffer
            for _ in 0..(next() % 4) {
                let at = (next() % buffer.len() as u64) as usize;
                buffer[at] = next() as u8;
            }
            if next() % 8 == 0 {
                let keep = (next() % (buffer.len() as u64 + 1)) as usize;
                buffer.truncate(keep);
            }
            if validate_filter(&buffer) != STATUS_SUCCESS {
                continue;
            }
            accepted += 1;
            let count = read_u32(&buffer, FILTER_CONDITION_COUNT).unwrap() as usize;
            for index in 0..count {
                let high = read_u32(&buffer, condition(index) + CONDITION_HIGH).unwrap();
                for end in [CONDITION_VALUE, CONDITION_HIGH] {
                    if end == CONDITION_HIGH && high == FWP_EMPTY {
                        continue;
                    }
                    let at = condition(index) + end;
                    let kind = read_u32(&buffer, at + VALUE_TYPE).unwrap();
                    if kind <= FWP_UINT64 {
                        continue;
                    }
                    let size = read_u32(&buffer, at + VALUE_SIZE).unwrap() as usize;
                    let offset = read_u32(&buffer, at + VALUE_OFFSET).unwrap() as usize;
                    assert!(offset % 8 == 0 && offset + size <= buffer.len());
                    let data = &buffer[offset..offset + size];
                    match kind {
                        FWP_SID => assert!(sid_is_valid(data)),
                        FWP_UNICODE_STRING_TYPE => assert!(string_is_valid(data)),
                        FWP_BYTE_ARRAY16_TYPE => assert_eq!(size, 16),
                        _ => {}
                    }
                }
            }
        }
        // The mutations still leave enough valid requests to exercise the accepting paths
        assert!(accepted > 10_000, "only {accepted} accepted");
    }
}
