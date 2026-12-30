// Ordinary statistics clicks auto-save. Renderer defaults wait for Apply or OK.
use crate::{
    config::{self, Field, Raw},
    video,
};
use std::sync::atomic::{AtomicU32, Ordering};
use windows_sys::Win32::{
    Foundation::{CloseHandle, HANDLE, INVALID_HANDLE_VALUE},
    System::Memory::{
        CreateFileMappingW, FILE_MAP_WRITE, MEMORY_MAPPED_VIEW_ADDRESS, MapViewOfFile,
        PAGE_READWRITE, UnmapViewOfFile,
    },
};

// Wire order matches LivePreview.h. A complete snapshot fits in one aligned
// word, so consecutive clicks can coalesce without losing any toggles.
const KEYS: [&str; 4] = [
    "ShowStatistics",
    "ShowFeatureBadges",
    "ShowEditionDetails",
    "ShowMfgMotion",
];
pub fn is_stat(key: &str) -> bool {
    key == "ShowDepthOverlay" || KEYS.contains(&key)
}

struct Signal(HANDLE, MEMORY_MAPPED_VIEW_ADDRESS);
impl Signal {
    fn open(mapping: &str) -> Result<Self, String> {
        let name: Vec<_> = mapping.encode_utf16().chain([0]).collect();
        let bytes = size_of::<AtomicU32>();
        unsafe {
            let handle = CreateFileMappingW(
                INVALID_HANDLE_VALUE,
                std::ptr::null(),
                PAGE_READWRITE,
                0,
                bytes as u32,
                name.as_ptr(),
            );
            if handle.is_null() {
                return Err(std::io::Error::last_os_error().to_string());
            }
            let view = MapViewOfFile(handle, FILE_MAP_WRITE, 0, 0, bytes);
            if view.Value.is_null() {
                let error = std::io::Error::last_os_error();
                CloseHandle(handle);
                return Err(error.to_string());
            }
            Ok(Self(handle, view))
        }
    }
    fn publish(&self, bits: u32) {
        // MapViewOfFile returns an aligned view for the lifetime of self.
        let word = unsafe { &*self.1.Value.cast::<AtomicU32>() };
        let _ = word.try_update(Ordering::SeqCst, Ordering::SeqCst, |old| {
            Some(((old & !15).wrapping_add(16)).max(16) | bits)
        });
    }
}
impl Drop for Signal {
    fn drop(&mut self) {
        unsafe {
            UnmapViewOfFile(self.1);
            CloseHandle(self.0);
        }
    }
}

pub fn replay(corner: u32, logo: bool) -> Result<(), String> {
    if corner > 4 || (corner == 0 && !logo) {
        return Err("Enable a logo or playback badges first.".into());
    }
    let name: Vec<u16> = r"Local\MPCEdition.Osd.v1"
        .encode_utf16()
        .chain([0])
        .collect();
    // Only signal a running renderer. Never queue commands for a future graph.
    let h = unsafe {
        windows_sys::Win32::System::Memory::OpenFileMappingW(FILE_MAP_WRITE, 0, name.as_ptr())
    };
    if h.is_null() {
        return Err("Start playback with the updated video renderer.".into());
    }
    let view = unsafe { MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, size_of::<AtomicU32>()) };
    if view.Value.is_null() {
        unsafe { CloseHandle(h) };
        return Err("OSD unavailable.".into());
    }
    Signal(h, view).publish(corner | (u32::from(logo) << 3));
    Ok(())
}

fn open_signal(overlay: bool) -> Result<Signal, String> {
    Signal::open(if overlay {
        r"Local\MPCEdition.DepthOverlay.v1"
    } else {
        r"Local\MPCEdition.Stats.v1"
    })
}

fn flags(fields: &[Field], values: &[f64], overlay: bool) -> Result<u32, String> {
    let keys: &[&str] = if overlay {
        &["ShowDepthOverlay"]
    } else {
        &KEYS
    };
    let mut bits = 0;
    for (bit, key) in keys.iter().enumerate() {
        let index = fields
            .iter()
            .position(|f| f.key == *key)
            .ok_or("Missing statistics field.")?;
        bits |= u32::from(values[index] != 0.) << bit;
    }
    Ok(bits)
}

// Reserve the mappings before the transaction, publish only after it succeeds.
pub fn prepare(
    fields: &[Field],
    before: &[f64],
    after: &[f64],
) -> Result<impl FnOnce() + use<>, String> {
    let mut pending = Vec::new();
    for overlay in [false, true] {
        if fields
            .iter()
            .zip(before)
            .zip(after)
            .any(|((f, a), b)| a != b && is_stat(f.key) && (f.key == "ShowDepthOverlay") == overlay)
        {
            pending.push((open_signal(overlay)?, flags(fields, after, overlay)?));
        }
    }
    Ok(move || {
        for (signal, bits) in pending {
            signal.publish(bits);
        }
    })
}

pub fn save(
    raw: &mut Raw,
    fields: &[Field],
    before: &mut [f64],
    i: usize,
    on: bool,
) -> Result<(), String> {
    crate::registration::check_access(0)?;
    let signal = open_signal(fields.get(i).is_some_and(|f| f.key == "ShowDepthOverlay"))?;
    commit(raw, fields, before, i, on, &signal, |base, patch| {
        config::save(0, base, patch)
    })
}

fn commit(
    raw: &mut Raw,
    fields: &[Field],
    before: &mut [f64],
    i: usize,
    on: bool,
    signal: &Signal,
    persist: impl FnOnce(&Raw, &Raw) -> Result<(), String>,
) -> Result<(), String> {
    if before.len() != fields.len() || !fields.get(i).is_some_and(|f| is_stat(f.key)) {
        return Err("Invalid statistics field.".into());
    }
    // Encode against the saved snapshot, never the pending color/profile edits.
    // This also preserves the old ShowFeatureBadges -> ShowEditionOSD fallback.
    let mut after = before.to_vec();
    after[i] = u32::from(on) as f64;
    let patch = video::encode(raw, fields, before, &after)?;
    let bits = flags(fields, &after, fields[i].key == "ShowDepthOverlay")?;
    persist(raw, &patch)?;
    signal.publish(bits);
    for (key, value) in patch {
        // Registry values are case insensitive. Keep the existing name as
        // enumerated by Windows for the next optimistic snapshot comparison.
        if let Some((_, existing)) = raw.iter_mut().find(|(k, _)| k.eq_ignore_ascii_case(&key)) {
            *existing = value;
        } else {
            raw.insert(key, value);
        }
    }
    before[i] = after[i];
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn staged_defaults_round_trip_without_touching_saved_settings() {
        for research in [false, true] {
            let fields = video::control_fields(research);
            let defaults: Vec<_> = fields.iter().map(|f| f.default).collect();
            let mut raw = Raw::new();
            let mut custom = defaults.clone();
            for (v, field) in custom.iter_mut().zip(&fields) {
                if is_stat(field.key) {
                    *v = 1. - *v;
                }
                if field.key == "AdaptiveToneStrength" {
                    *v = 35.;
                }
            }
            raw.extend(video::encode(&raw, &fields, &defaults, &custom).unwrap());
            let before = video::decode(&raw, &fields).unwrap();
            let patch = video::encode(&raw, &fields, &before, &defaults).unwrap();
            assert_eq!(video::decode(&raw, &fields).unwrap(), custom);
            raw.extend(patch);
            let saved = video::decode(&raw, &fields).unwrap();
            assert_eq!(saved, defaults);
            assert_eq!(
                flags(&fields, &saved, false).unwrap() ^ flags(&fields, &before, false).unwrap(),
                15
            );
            if research {
                assert_eq!(flags(&fields, &saved, true).unwrap(), 0);
            }
            assert!(
                video::encode(&raw, &fields, &saved, &defaults)
                    .unwrap()
                    .is_empty()
            );
        }
    }

    #[test]
    fn isolated_depth_overlay() {
        let writer = Signal::open(&format!(
            r"Local\MPCEdition.TestOverlay.{}",
            std::process::id()
        ))
        .unwrap();
        let fields = video::control_fields(true);
        let i = fields
            .iter()
            .position(|f| f.key == "ShowDepthOverlay")
            .unwrap();
        let mut raw = Raw::new();
        let mut before = video::decode(&raw, &fields).unwrap();
        for on in [true, false] {
            commit(
                &mut raw,
                &fields,
                &mut before,
                i,
                on,
                &writer,
                |_, patch| {
                    assert_eq!(patch.len(), 1);
                    assert!(patch.contains_key("ShowDepthOverlay"));
                    Ok(())
                },
            )
            .unwrap();
            assert_eq!(
                unsafe { &*writer.1.Value.cast::<AtomicU32>() }.load(Ordering::SeqCst) & 15,
                u32::from(on)
            );
            assert_eq!(before, video::decode(&raw, &fields).unwrap());
        }
    }
    #[test]
    fn isolated_statistics_commits() {
        let name = format!(r"Local\MPCEdition.Stats.Test.{}", std::process::id());
        let reader = Signal::open(&name).unwrap();
        let writer = Signal::open(&name).unwrap();
        let received = || unsafe { &*reader.1.Value.cast::<AtomicU32>() }.load(Ordering::SeqCst);
        let mut fields = video::control_fields(false);
        // Wire order must not depend on how the UI orders its rows.
        fields.reverse();
        let index = |key: &str| fields.iter().position(|f| f.key == key).unwrap();
        assert!(!fields.iter().any(|f| f.key == "ResizeStatistics"));
        assert_eq!(fields.iter().filter(|f| is_stat(f.key)).count(), 4);
        let mut raw = Raw::from([
            ("showstatistics".into(), (4, 0u32.to_le_bytes().to_vec())),
            ("Unknown".into(), (3, vec![1, 2])),
        ]);
        let mut before = video::decode(&raw, &fields).unwrap();
        for (step, (key, on, bits)) in [
            ("ShowStatistics", true, 3),
            ("ShowFeatureBadges", false, 1),
            ("ShowEditionDetails", true, 5),
            ("ShowMfgMotion", true, 13),
            ("ShowStatistics", false, 12),
        ]
        .into_iter()
        .enumerate()
        {
            assert_eq!(fields[index(key)].group, "Statistics & Diagnostics");
            let baseline = raw.clone();
            commit(
                &mut raw,
                &fields,
                &mut before,
                index(key),
                on,
                &writer,
                |base, patch| {
                    assert_eq!(base, &baseline);
                    assert!(patch.contains_key(key));
                    assert!(patch.keys().all(|k| k == key || k == "ShowEditionOSD"));
                    assert_eq!(received() >> 4, step as u32);
                    Ok(())
                },
            )
            .unwrap();
            assert_eq!(received(), ((step as u32 + 1) << 4) | bits);
            assert_eq!(video::decode(&raw, &fields).unwrap(), before);
            assert_eq!(before[index("PlaybackBadgeCorner")], 1.);
            assert!(!raw.contains_key("ShowStatistics"));
            assert_eq!(raw["Unknown"], baseline["Unknown"]);
        }
        let unchanged = (raw.clone(), before.clone(), received());
        assert!(
            commit(
                &mut raw,
                &fields,
                &mut before,
                index("ShowStatistics"),
                true,
                &writer,
                |_, _| Err("conflict".into())
            )
            .is_err()
        );
        assert!(
            commit(
                &mut raw,
                &fields,
                &mut before,
                index("ShowStartupLogo"),
                true,
                &writer,
                |_, _| panic!("OSD must not be written by statistics")
            )
            .is_err()
        );
        assert_eq!((raw, before, received()), unchanged);
    }
}
