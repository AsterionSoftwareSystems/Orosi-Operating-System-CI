// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Objects of a program that want to hear about sessions
// COPYRIGHT:   Copyright 2026 Leeway Open Software

use crate::ffi;
use core::ffi::c_void;
use core::ptr::{null_mut, NonNull};

type Guid = [u8; 16];

/// A counted reference to an object of COM.
pub struct Object(NonNull<c_void>);

// SAFETY: these interfaces are called from threads of the audio system, and the program knows that.
unsafe impl Send for Object {}

impl Object {
    /// One more reference. `None` for a null pointer.
    ///
    /// # Safety
    /// `p` is an object of COM or null.
    pub unsafe fn of(p: *mut c_void) -> Option<Self> {
        let o = NonNull::new(p)?;
        // SAFETY: as promised by the caller. AddRef is the second function.
        unsafe { function::<unsafe extern "system" fn(*mut c_void) -> u32>(o, 1)(p) };
        Some(Self(o))
    }

    pub fn share(&self) -> Option<Self> {
        // SAFETY: the reference that `self` holds keeps the object.
        unsafe { Self::of(self.0.as_ptr()) }
    }

    pub fn pointer(&self) -> *mut c_void {
        self.0.as_ptr()
    }
}

impl Drop for Object {
    fn drop(&mut self) {
        // SAFETY: gives back the reference that `self` holds. Release is the third function.
        unsafe { function::<unsafe extern "system" fn(*mut c_void) -> u32>(self.0, 2)(self.0.as_ptr()) };
    }
}

/// # Safety
/// `o` is an object of COM whose function at place `at` has the type `F`, a function pointer.
unsafe fn function<F: Copy>(o: NonNull<c_void>, at: usize) -> F {
    const { assert!(size_of::<F>() == size_of::<usize>()) };
    // SAFETY: an object of COM starts with the address of its functions.
    unsafe { (*o.as_ptr().cast::<*const F>()).add(at).read() }
}

/// `IAudioSessionEvents`. What the program answers does not matter.
pub struct Events(Object);

impl Events {
    /// # Safety
    /// `p` is an `IAudioSessionEvents` or null.
    pub unsafe fn of(p: *mut c_void) -> Option<Self> {
        // SAFETY: as promised by the caller.
        unsafe { Object::of(p) }.map(Self)
    }

    pub fn share(&self) -> Option<Self> {
        self.0.share().map(Self)
    }

    pub fn pointer(&self) -> *mut c_void {
        self.0.pointer()
    }

    fn text(&self, at: usize, text: &[u16; 260], context: &Guid) {
        // SAFETY: OnDisplayNameChanged and OnIconPathChanged have this type. Both values live during the call.
        unsafe { function::<unsafe extern "system" fn(*mut c_void, *const u16, *const Guid) -> i32>(self.0 .0, at)(self.pointer(), text.as_ptr(), context) };
    }

    /// `text` ends with zero, as everywhere below.
    pub fn name(&self, text: &[u16; 260], context: &Guid) {
        self.text(3, text, context);
    }

    pub fn icon(&self, text: &[u16; 260], context: &Guid) {
        self.text(4, text, context);
    }

    pub fn volume(&self, volume: f32, mute: bool, context: &Guid) {
        // SAFETY: the type of OnSimpleVolumeChanged. The GUID lives during the call.
        unsafe { function::<unsafe extern "system" fn(*mut c_void, f32, i32, *const Guid) -> i32>(self.0 .0, 5)(self.pointer(), volume, i32::from(mute), context) };
    }

    /// `changed` is a channel, or `u32::MAX` for more than one. The program may write into its copy of `levels`.
    pub fn levels(&self, channels: u32, mut levels: [f32; 8], changed: u32, context: &Guid) {
        // SAFETY: the type of OnChannelVolumeChanged. Never more channels than there are values, which live during the call.
        unsafe { function::<unsafe extern "system" fn(*mut c_void, u32, *mut f32, u32, *const Guid) -> i32>(self.0 .0, 6)(self.pointer(), channels.min(8), levels.as_mut_ptr(), changed, context) };
    }

    pub fn group(&self, group: &Guid, context: &Guid) {
        // SAFETY: the type of OnGroupingParamChanged. Both live during the call.
        unsafe { function::<unsafe extern "system" fn(*mut c_void, *const Guid, *const Guid) -> i32>(self.0 .0, 7)(self.pointer(), group, context) };
    }

    pub fn state(&self, state: u32) {
        // SAFETY: the type of OnStateChanged.
        unsafe { function::<unsafe extern "system" fn(*mut c_void, u32) -> i32>(self.0 .0, 8)(self.pointer(), state) };
    }
}

/// # Safety
/// The caller has a reference to this object of COM and does not use it any more.
pub unsafe fn give_back(p: *mut c_void) {
    if let Some(o) = NonNull::new(p) {
        drop(Object(o));
    }
}

/// Calls OnSessionCreated of an `IAudioSessionNotification`.
///
/// # Safety
/// `listener` is one, and `session` is an `IAudioSessionControl`.
pub unsafe fn tell_created(listener: &Object, session: *mut c_void) {
    // SAFETY: the type of that function; the rest as promised by the caller.
    unsafe { function::<unsafe extern "system" fn(*mut c_void, *mut c_void) -> i32>(listener.0, 3)(listener.pointer(), session) };
}

/// The calling thread may use COM until it ends. What the program does in a notice can need it.
pub fn use_com() {
    // SAFETY: no pointer is used. A failure changes nothing for us.
    unsafe { ffi::CoInitializeEx(null_mut(), 0) };
}
