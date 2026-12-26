// PROJECT:     Orosi audio engine
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Names of saved volumes
// COPYRIGHT:   Copyright 2026 Leeway Open Software

/// Longest name with its zero: a device, a GUID, a path.
pub const NAME: usize = 2 * 260 + 48;

/// A GUID as {01234567-89AB-CDEF-0123-456789ABCDEF}. Its first three parts are numbers with the lowest byte first.
fn guid_text(guid: &[u8; 16], mut push: impl FnMut(u16)) {
    const ORDER: [usize; 16] = [3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15];
    push(u16::from(b'{'));
    for (i, at) in ORDER.iter().enumerate() {
        if matches!(i, 4 | 6 | 8 | 10) {
            push(u16::from(b'-'));
        }
        let b = guid.get(*at).copied().unwrap_or(0);
        for d in [b >> 4, b & 15] {
            push(u16::from(if d < 10 { b'0' + d } else { b'A' + d - 10 }));
        }
    }
    push(u16::from(b'}'));
}

/// The name under which the volume of a session is saved. `None` if the path is not known.
pub fn volume_name(device: &[u16], guid: &[u8; 16], path: &[u16]) -> Option<[u16; NAME]> {
    let bar = u16::from(b'|');
    let mut name = [0; NAME];
    let mut room = name.iter_mut();
    let mut whole = true;
    let mut push = |u| match room.next() {
        Some(to) => *to = u,
        None => whole = false,
    };
    path.first().filter(|u| **u != 0)?;
    device.iter().copied().take_while(|u| *u != 0).for_each(&mut push);
    push(bar);
    guid_text(guid, &mut push);
    push(bar);
    path.iter().copied().take_while(|u| *u != 0).for_each(&mut push);
    (whole && name.last() == Some(&0)).then_some(name)
}

/// Copies a text up to its zero. What does not fit is cut off, and the last place stays zero.
pub fn cut<const N: usize>(from: &[u16]) -> [u16; N] {
    let mut to = [0; N];
    to.iter_mut().take(N.saturating_sub(1)).zip(from.iter().take_while(|u| **u != 0)).for_each(|(t, f)| *t = *f);
    to
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::string::String;
    use std::vec::Vec;

    fn units(s: &str) -> Vec<u16> {
        s.encode_utf16().chain([0, 7]).collect()
    }

    #[test]
    fn saved_volumes() {
        let guid = [0x67, 0x45, 0x23, 0x01, 0xAB, 0x89, 0xEF, 0xCD, 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF];
        let n = volume_name(&units("{0.0}.{d}"), &guid, &units("C:\\a.exe")).unwrap();
        let text = String::from_utf16_lossy(n.split(|u| *u == 0).next().unwrap());
        assert_eq!(text, "{0.0}.{d}|{01234567-89AB-CDEF-0123-456789ABCDEF}|C:\\a.exe");
        assert!(volume_name(&units("d"), &guid, &units("")).is_none(), "unknown program");
        assert!(volume_name(&[65; 64], &guid, &[65; 259]).is_some());
        assert!(volume_name(&[65; 300], &guid, &[65; 259]).is_none(), "too long");
    }

    #[test]
    fn long_texts() {
        assert_eq!(cut::<4>(&units("abcdef")), [97, 98, 99, 0]);
        assert_eq!(cut::<4>(&units("a")), [97, 0, 0, 0]);
    }
}
