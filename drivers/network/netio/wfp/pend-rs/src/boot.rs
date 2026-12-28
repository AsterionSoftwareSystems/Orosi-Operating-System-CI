//! Admission of the WFP boot-time store that netio reads at boot
//! (`Services\BFE\Parameters\Policy\BootTime`, written only by the BFE service).
//!
//! The store is administrator-readable registry read before any service runs, so it is untrusted
//! input. netio does the registry I/O and adds the filters; this module decides, value by value,
//! which ones it may add, and at the end what the boot gets: nothing, the filters it added, or
//! the synthetic boot set (inbound block) when the firewall is enabled and the store is unusable.
//! A bad value is skipped, never fatal: the boot always continues.
//!
//! Each filter value is the encoded filter of the management device's filter add request, checked
//! by the same decoder (`ioctl::validate_filter`). No heap, no indexing that can fail, checked
//! arithmetic only: panic-free.

use crate::ioctl::validate_filter;
use crate::{STATUS_INVALID_PARAMETER, STATUS_SUCCESS};

/// `REG_BINARY`: the only value type a filter may have.
pub const REG_BINARY: u32 = 3;
/// The store version this loader reads.
pub const BOOT_VERSION: u32 = 1;
/// Largest filter value read.
pub const BOOT_MAX_VALUE: u32 = 64 * 1024;
/// Values examined, and bytes read, before the loader stops.
pub const BOOT_MAX_VALUES: u32 = 1024;
pub const BOOT_MAX_TOTAL: u32 = 4 * 1024 * 1024;

/// How the store opened.
pub const STORE_ABSENT: u32 = 0;
pub const STORE_PRESENT: u32 = 1;
pub const STORE_UNREADABLE: u32 = 2;

/// What the boot gets.
pub const BOOT_NOTHING: u32 = 0;
pub const BOOT_KEEP: u32 = 1;
pub const BOOT_SYNTHETIC: u32 = 2;

/// A value whose type is not `REG_BINARY`.
pub const STATUS_OBJECT_TYPE_MISMATCH: i32 = 0xC000_0024_u32 as i32;
/// A value longer than `BOOT_MAX_VALUE`.
pub const STATUS_INVALID_BUFFER_SIZE: i32 = 0xC000_0206_u32 as i32;
/// A bound of the whole store is reached: stop reading.
pub const STATUS_QUOTA_EXCEEDED: i32 = 0xC000_0044_u32 as i32;

/// The loader's state, owned by netio for one load (`WFP_BOOT_STATE` in C, same layout).
#[repr(C)]
#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
pub struct BootState {
    /// `STORE_*`, after the version check.
    pub store: u32,
    /// Values examined, filters admitted, values refused, and bytes read.
    pub values: u32,
    pub admitted: u32,
    pub refused: u32,
    pub total: u32,
}

impl BootState {
    /// The store opened as `store`; `version` is its `Version` value if it has one. A present
    /// store with no or another version is unusable.
    pub fn begin(store: u32, version: Option<u32>) -> BootState {
        let store = match store {
            STORE_ABSENT => STORE_ABSENT,
            STORE_PRESENT if version == Some(BOOT_VERSION) => STORE_PRESENT,
            _ => STORE_UNREADABLE,
        };
        BootState { store, ..BootState::default() }
    }

    /// The next value, before its data is read: `STATUS_SUCCESS` to read it, `STATUS_QUOTA_EXCEEDED`
    /// to stop reading, anything else to skip it.
    pub fn check_value(&mut self, value_type: u32, length: u32) -> i32 {
        if self.store != STORE_PRESENT {
            return STATUS_INVALID_PARAMETER;
        }
        if self.values >= BOOT_MAX_VALUES {
            return STATUS_QUOTA_EXCEEDED;
        }
        // Counted before any other rule, so that a refused value is never taken for no value.
        self.values = self.values.saturating_add(1);
        let status = if value_type != REG_BINARY {
            STATUS_OBJECT_TYPE_MISMATCH
        } else if length > BOOT_MAX_VALUE {
            STATUS_INVALID_BUFFER_SIZE
        } else {
            match self.total.checked_add(length) {
                Some(total) if total <= BOOT_MAX_TOTAL => {
                    self.total = total;
                    return STATUS_SUCCESS;
                }
                _ => STATUS_QUOTA_EXCEEDED,
            }
        };
        self.refused = self.refused.saturating_add(1);
        status
    }

    /// The store could not be read further. Before any value was examined, nothing tells it from
    /// a damaged store: it is unreadable. After that, the counts stand.
    pub fn read_failed(&mut self) {
        if self.store == STORE_PRESENT && self.values == 0 {
            self.store = STORE_UNREADABLE;
        }
    }

    /// The data of a value `check_value` let through: `STATUS_SUCCESS` to add it as a filter.
    pub fn check_filter(&mut self, data: &[u8]) -> i32 {
        let status = validate_filter(data);
        if status == STATUS_SUCCESS {
            self.admitted = self.admitted.saturating_add(1);
        } else {
            self.refused = self.refused.saturating_add(1);
        }
        status
    }

    /// The engine refused to add a filter `check_filter` admitted.
    pub fn add_failed(&mut self) {
        if self.admitted > 0 {
            self.admitted -= 1;
            self.refused = self.refused.saturating_add(1);
        }
    }

    /// What the boot gets. `armed`: the firewall is enabled in some profile. A store that is
    /// unreadable, or whose every value was refused, is unusable; with the firewall enabled that
    /// gives the synthetic boot set, never an open boot. An absent store is no policy: open.
    pub fn outcome(&self, armed: bool) -> u32 {
        let unusable = match self.store {
            STORE_ABSENT => return BOOT_NOTHING,
            STORE_PRESENT => self.values > 0 && self.admitted == 0,
            _ => true,
        };
        match (unusable, armed) {
            (false, _) => BOOT_KEEP,
            (true, true) => BOOT_SYNTHETIC,
            (true, false) => BOOT_NOTHING,
        }
    }
}

/// C entry point: starts a load. `has_version` is nonzero if the store has a `Version` value.
///
/// # Safety
/// `state` must point to a writable `WFP_BOOT_STATE`.
#[no_mangle]
pub unsafe extern "C" fn wfp_boot_begin(state: *mut BootState, store: u32, has_version: u32, version: u32) -> i32 {
    if state.is_null() {
        return STATUS_INVALID_PARAMETER;
    }
    let version = if has_version != 0 { Some(version) } else { None };
    // SAFETY: see above.
    unsafe { *state = BootState::begin(store, version) };
    STATUS_SUCCESS
}

/// C entry point: `BootState::check_value`.
///
/// # Safety
/// `state` must point to a `WFP_BOOT_STATE` that `wfp_boot_begin` set up.
#[no_mangle]
pub unsafe extern "C" fn wfp_boot_check_value(state: *mut BootState, value_type: u32, length: u32) -> i32 {
    // SAFETY: see above.
    match unsafe { state.as_mut() } {
        Some(state) => state.check_value(value_type, length),
        None => STATUS_INVALID_PARAMETER,
    }
}

/// C entry point: `BootState::read_failed`.
///
/// # Safety
/// As for `wfp_boot_check_value`.
#[no_mangle]
pub unsafe extern "C" fn wfp_boot_read_failed(state: *mut BootState) {
    // SAFETY: see above.
    if let Some(state) = unsafe { state.as_mut() } {
        state.read_failed();
    }
}

/// C entry point: `BootState::check_filter` on the `length` bytes at `data`.
///
/// # Safety
/// `state` as for `wfp_boot_check_value`; `data` must point to `length` readable bytes of a
/// kernel buffer that do not change during the call.
#[no_mangle]
pub unsafe extern "C" fn wfp_boot_check_filter(state: *mut BootState, data: *const u8, length: u32) -> i32 {
    // SAFETY: see above.
    let state = match unsafe { state.as_mut() } {
        Some(state) => state,
        None => return STATUS_INVALID_PARAMETER,
    };
    if data.is_null() || length as usize > isize::MAX as usize {
        state.refused = state.refused.saturating_add(1);
        return STATUS_INVALID_PARAMETER;
    }
    // SAFETY: see above.
    state.check_filter(unsafe { core::slice::from_raw_parts(data, length as usize) })
}

/// C entry point: `BootState::add_failed`.
///
/// # Safety
/// As for `wfp_boot_check_value`.
#[no_mangle]
pub unsafe extern "C" fn wfp_boot_add_failed(state: *mut BootState) {
    // SAFETY: see above.
    if let Some(state) = unsafe { state.as_mut() } {
        state.add_failed();
    }
}

/// C entry point: `BootState::outcome`, `BOOT_NOTHING` without a state.
///
/// # Safety
/// As for `wfp_boot_check_value`.
#[no_mangle]
pub unsafe extern "C" fn wfp_boot_outcome(state: *const BootState, armed: u32) -> u32 {
    // SAFETY: see above.
    match unsafe { state.as_ref() } {
        Some(state) => state.outcome(armed != 0),
        None => BOOT_NOTHING,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ioctl::{FILTER_CONDITIONS, FILTER_CONDITION_COUNT};

    /// A valid encoded filter with no conditions.
    fn filter() -> Vec<u8> {
        vec![0u8; FILTER_CONDITIONS]
    }

    fn present() -> BootState {
        BootState::begin(STORE_PRESENT, Some(BOOT_VERSION))
    }

    fn add(state: &mut BootState, data: &[u8]) -> i32 {
        match state.check_value(REG_BINARY, data.len() as u32) {
            STATUS_SUCCESS => state.check_filter(data),
            status => status,
        }
    }

    #[test]
    fn absent_store_is_open() {
        let state = BootState::begin(STORE_ABSENT, None);
        assert_eq!(state.outcome(false), BOOT_NOTHING);
        assert_eq!(state.outcome(true), BOOT_NOTHING);
    }

    #[test]
    fn unreadable_store_gives_the_synthetic_set_when_armed() {
        for state in [
            BootState::begin(STORE_UNREADABLE, None),
            BootState::begin(STORE_PRESENT, None),
            BootState::begin(STORE_PRESENT, Some(2)),
            BootState::begin(7, Some(BOOT_VERSION)),
        ] {
            assert_eq!(state.store, STORE_UNREADABLE);
            assert_eq!(state.outcome(true), BOOT_SYNTHETIC);
            assert_eq!(state.outcome(false), BOOT_NOTHING);
        }
        let mut state = BootState::begin(STORE_UNREADABLE, None);
        assert_eq!(state.check_value(REG_BINARY, 8), STATUS_INVALID_PARAMETER);
        assert_eq!(state.values, 0);
    }

    #[test]
    fn empty_store_is_an_empty_policy() {
        let state = present();
        assert_eq!(state.outcome(true), BOOT_KEEP);
        assert_eq!(state.outcome(false), BOOT_KEEP);
    }

    #[test]
    fn bad_values_are_skipped() {
        let mut state = present();
        assert_eq!(state.check_value(1, 8), STATUS_OBJECT_TYPE_MISMATCH);
        assert_eq!(state.check_value(REG_BINARY, BOOT_MAX_VALUE + 1), STATUS_INVALID_BUFFER_SIZE);
        assert_eq!(add(&mut state, &[0u8; 4]), STATUS_INVALID_PARAMETER);
        assert_eq!(add(&mut state, &filter()), STATUS_SUCCESS);
        assert_eq!((state.values, state.admitted, state.refused), (4, 1, 3));
        assert_eq!(state.total as usize, 4 + FILTER_CONDITIONS);
        assert_eq!(state.outcome(true), BOOT_KEEP);
    }

    #[test]
    fn a_store_with_every_value_refused_is_unusable() {
        let mut state = present();
        assert_eq!(state.check_value(1, 8), STATUS_OBJECT_TYPE_MISMATCH);
        let mut bad = filter();
        bad[FILTER_CONDITION_COUNT] = 1;
        assert_eq!(add(&mut state, &bad), STATUS_INVALID_PARAMETER);
        assert_eq!(state.outcome(true), BOOT_SYNTHETIC);
        assert_eq!(state.outcome(false), BOOT_NOTHING);
        // as is one whose only admitted filter the engine refused
        let mut state = present();
        assert_eq!(add(&mut state, &filter()), STATUS_SUCCESS);
        state.add_failed();
        assert_eq!((state.admitted, state.refused), (0, 1));
        assert_eq!(state.outcome(true), BOOT_SYNTHETIC);
        state.add_failed();
        assert_eq!((state.admitted, state.refused), (0, 1));
    }

    #[test]
    fn bounds_stop_the_load() {
        let mut state = present();
        for _ in 0..BOOT_MAX_VALUES {
            assert_eq!(add(&mut state, &filter()), STATUS_SUCCESS);
        }
        assert_eq!(state.check_value(REG_BINARY, 8), STATUS_QUOTA_EXCEEDED);
        assert_eq!(state.values, BOOT_MAX_VALUES);
        assert_eq!(state.outcome(true), BOOT_KEEP);

        let mut state = present();
        for _ in 0..BOOT_MAX_TOTAL / BOOT_MAX_VALUE {
            assert_eq!(state.check_value(REG_BINARY, BOOT_MAX_VALUE), STATUS_SUCCESS);
        }
        assert_eq!(state.check_value(REG_BINARY, 1), STATUS_QUOTA_EXCEEDED);
        assert_eq!(state.check_value(REG_BINARY, u32::MAX), STATUS_INVALID_BUFFER_SIZE);
        assert_eq!(state.total, BOOT_MAX_TOTAL);
        assert_eq!((state.values, state.refused), (BOOT_MAX_TOTAL / BOOT_MAX_VALUE + 2, 2));
    }

    /// A store that fails to read before any value was examined is unreadable; later, the counts
    /// stand.
    #[test]
    fn a_read_failure_before_any_value_is_unreadable() {
        let mut state = present();
        state.read_failed();
        assert_eq!(state.store, STORE_UNREADABLE);
        assert_eq!(state.outcome(true), BOOT_SYNTHETIC);
        assert_eq!(state.outcome(false), BOOT_NOTHING);

        let mut state = present();
        assert_eq!(add(&mut state, &filter()), STATUS_SUCCESS);
        state.read_failed();
        assert_eq!(state.store, STORE_PRESENT);
        assert_eq!(state.outcome(true), BOOT_KEEP);

        let mut state = BootState::begin(STORE_ABSENT, None);
        state.read_failed();
        assert_eq!(state.outcome(true), BOOT_NOTHING);
        unsafe { wfp_boot_read_failed(core::ptr::null_mut()) };
    }

    /// A value too large for the whole store is refused as oversized, not taken for the end of
    /// the store: alone, it leaves the store unusable, never an empty policy.
    #[test]
    fn an_oversized_first_value_makes_the_store_unusable() {
        for value_type in [REG_BINARY, 4] {
            let mut state = present();
            assert_ne!(state.check_value(value_type, BOOT_MAX_TOTAL + 1), STATUS_QUOTA_EXCEEDED);
            assert_eq!((state.values, state.refused, state.total), (1, 1, 0));
            assert_eq!(state.outcome(true), BOOT_SYNTHETIC);
            assert_eq!(state.outcome(false), BOOT_NOTHING);
        }
    }

    #[test]
    fn c_entry_points() {
        unsafe {
            assert_eq!(wfp_boot_begin(core::ptr::null_mut(), STORE_PRESENT, 1, 1), STATUS_INVALID_PARAMETER);
            let mut state = BootState::default();
            assert_eq!(wfp_boot_begin(&mut state, STORE_PRESENT, 1, BOOT_VERSION), STATUS_SUCCESS);
            let data = filter();
            assert_eq!(wfp_boot_check_value(&mut state, REG_BINARY, data.len() as u32), STATUS_SUCCESS);
            assert_eq!(wfp_boot_check_filter(&mut state, core::ptr::null(), 8), STATUS_INVALID_PARAMETER);
            assert_eq!(wfp_boot_check_filter(&mut state, data.as_ptr(), data.len() as u32), STATUS_SUCCESS);
            wfp_boot_add_failed(core::ptr::null_mut());
            assert_eq!(wfp_boot_outcome(&state, 1), BOOT_KEEP);
            assert_eq!(wfp_boot_outcome(core::ptr::null(), 1), BOOT_NOTHING);
            assert_eq!(wfp_boot_check_value(core::ptr::null_mut(), REG_BINARY, 8), STATUS_INVALID_PARAMETER);
        }
        assert_eq!(core::mem::size_of::<BootState>(), 20);
    }

    /// No input panics, and the loader admits exactly what the decoder accepts: mutated filters
    /// from a seeded generator (offline, bounded: 200000 inputs).
    #[test]
    fn no_panic_fuzz() {
        let mut seed: u64 = 0x9E37_79B9_7F4A_7C15;
        let mut next = move || {
            seed ^= seed << 13;
            seed ^= seed >> 7;
            seed ^= seed << 17;
            seed
        };
        for _ in 0..200_000 {
            let r = next();
            let mut data = vec![0u8; FILTER_CONDITIONS + (r % 400) as usize];
            data[FILTER_CONDITION_COUNT] = (r >> 16) as u8 % 4;
            for _ in 0..(r >> 24) % 12 {
                let at = (next() % data.len() as u64) as usize;
                data[at] = next() as u8;
            }
            let cut = if r & 0x100 != 0 { (next() % data.len() as u64) as usize } else { data.len() };
            let data = &data[..cut];
            let mut state = present();
            let value_type = if r & 0x200 != 0 { REG_BINARY } else { (next() % 12) as u32 };
            let status = match state.check_value(value_type, data.len() as u32) {
                STATUS_SUCCESS => state.check_filter(data),
                status => status,
            };
            if value_type == REG_BINARY {
                assert_eq!(status, validate_filter(data));
            }
            assert_eq!(state.values, state.admitted + state.refused);
            assert_eq!(state.outcome(true) == BOOT_KEEP, status == STATUS_SUCCESS);
        }
    }
}
