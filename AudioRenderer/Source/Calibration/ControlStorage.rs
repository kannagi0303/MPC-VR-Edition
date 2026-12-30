// x64 persisted layout in AudioRenderer/Source/Calibration/SpeakerLayout.h.
// Keep the raw bytes so changing one control cannot reset unexposed settings.
use crate::config::{Field, Kind, Raw};
use std::time::{SystemTime, UNIX_EPOCH};
use windows_sys::Win32::System::Registry::{REG_BINARY, REG_DWORD, REG_QWORD};

pub const KEY: &str = r"Software\MPC-AR-Edition";
#[cfg(test)]
const TRIANGLE: usize = 12;
#[cfg(test)]
const COUNT: usize = 19;
unsafe extern "C" {
    fn mpc_audio_transform(blob: *mut u8, routes: *mut u32, values: *mut f64, mode: u32) -> i32;
}

#[cfg(test)]
pub fn fields() -> Vec<Field> {
    crate::schema::bundled(1, false)
}

fn value<'a>(raw: &'a Raw, key: &str) -> Option<&'a (u32, Vec<u8>)> {
    raw.iter()
        .find(|(name, _)| name.eq_ignore_ascii_case(key))
        .map(|(_, v)| v)
}

#[derive(Clone, PartialEq)]
struct Playback([u8; 640]);
impl Playback {
    fn d(&self, at: usize) -> u32 {
        u32::from_le_bytes(self.0[at..at + 4].try_into().unwrap())
    }
    fn transform(
        &mut self,
        routes: &mut [u32; 2],
        values: &mut [f64],
        mode: u32,
    ) -> Result<(), String> {
        // Only the first 84 fields belong to the native codec. The optional
        // calibration switch is a separate DWORD and never changes PlaybackV5.
        if !matches!(values.len(), 84 | 85) {
            return Err("Audio settings layout changed.".into());
        }
        // The native codec works only on caller-owned buffers and retains no pointers.
        if unsafe {
            mpc_audio_transform(
                self.0.as_mut_ptr(),
                routes.as_mut_ptr(),
                values.as_mut_ptr(),
                mode,
            )
        } != 0
        {
            return Err("Invalid audio settings. Check placement and driver sizes.".into());
        }
        Ok(())
    }
    fn put(&mut self, at: usize, value: u32) {
        self.0[at..at + 4].copy_from_slice(&value.to_le_bytes())
    }
    #[cfg(test)]
    fn number(&mut self, at: usize, value: f64) {
        self.0[at..at + 8].copy_from_slice(&value.to_le_bytes())
    }
    fn read(raw: &Raw, _fields: &[Field]) -> Result<Self, String> {
        for key in raw.keys() {
            if key
                .to_ascii_lowercase()
                .strip_prefix("playbackv")
                .and_then(|v| v.parse::<u32>().ok())
                .is_some_and(|v| v > 5)
            {
                return Err(
                    "A newer audio settings format is present. Update Control Center.".into(),
                );
            }
        }
        let mut p = Self([0; 640]);
        p.transform(&mut [0; 2], &mut [0.; 84], 0)?;
        for (name, size, version) in [
            ("PlaybackV5", 640, 5),
            ("PlaybackV4", 632, 4),
            ("PlaybackV3", 624, 3),
            ("PlaybackV2", 600, 2),
            ("LayoutV1", 592, 1),
        ] {
            let Some((kind, data)) = value(raw, name) else {
                continue;
            };
            if *kind != REG_BINARY || data.len() != size {
                return Err(format!("Unsupported {name} layout. No changes saved."));
            }
            p.0[..size].copy_from_slice(data);
            if version > 1 && p.d(596) != version {
                return Err(format!("Unknown {name} version."));
            }
            p.put(596, 5);
            break;
        }
        Ok(p)
    }
}
fn route(raw: &Raw, key: &str, max: u32) -> Result<u32, String> {
    let Some((kind, data)) = value(raw, key) else {
        return Ok(0);
    };
    if *kind == REG_DWORD && data.len() == 4 {
        let v = u32::from_le_bytes(data[..].try_into().unwrap());
        if v <= max {
            return Ok(v);
        }
    }
    Err(format!("Unsupported audio mode in {key}."))
}

pub fn decode(raw: &Raw, fields: &[Field]) -> Result<Vec<f64>, String> {
    let mut p = Playback::read(raw, fields)?;
    let mut routes = [
        route(raw, "StereoRoom", 6)?,
        route(raw, "RearRelative", 17)?,
    ];
    let mut v = vec![0.; fields.len()];
    p.transform(&mut routes, &mut v, 1)?;
    if let Some(enabled) = v.get_mut(84) {
        *enabled = if value(raw, "SpeakerCalibration").is_some() {
            route(raw, "SpeakerCalibration", 1)? as f64
        } else {
            fields[84].default
        };
    }
    Ok(v)
}

pub fn encode(raw: &Raw, fields: &[Field], before: &[f64], after: &[f64]) -> Result<Raw, String> {
    // Ear distances round-trip through Cartesian coordinates. Use the same
    // tolerance as the native codec on successive Apply operations.
    if before.len() != fields.len()
        || after.len() != fields.len()
        || before
            .iter()
            .zip(decode(raw, fields)?)
            .enumerate()
            .any(|(i, (&a, b))| a != b && !(matches!(i, 13 | 14) && (a - b).abs() < 1e-9))
    {
        return Err("Audio settings changed. Refresh before applying.".into());
    }
    for ((f, &v), &old) in fields.iter().zip(after).zip(before) {
        if old == v {
            continue;
        }
        let valid = match &f.kind {
            Kind::Toggle => v == 0. || v == 1.,
            Kind::Choice(items) => items.iter().any(|&(n, _)| v == n as f64),
            Kind::Number(min, max, step) => {
                v >= *min && v <= *max && (*step != 1. || v.fract() == 0.)
            }
        };
        if !valid {
            return Err(format!("Invalid value for {}.", f.label));
        }
    }
    let mut changes = Raw::new();
    if after.get(84) != before.get(84) {
        changes.insert(
            "SpeakerCalibration".into(),
            (REG_DWORD, (after[84] as u32).to_le_bytes().to_vec()),
        );
    }
    let original = Playback::read(raw, fields)?;
    let mut p = original.clone();
    let old = [
        route(raw, "StereoRoom", 6)?,
        route(raw, "RearRelative", 17)?,
    ];
    let mut routes = old;
    p.transform(&mut routes, &mut after.to_vec(), 2)?;
    for (i, key) in ["StereoRoom", "RearRelative"].iter().enumerate() {
        if routes[i] != old[i] {
            changes.insert((*key).into(), (REG_DWORD, routes[i].to_le_bytes().to_vec()));
        }
    }
    if p != original {
        changes.insert("PlaybackV5".into(), (REG_BINARY, p.0.to_vec()));
    }
    if !changes.is_empty() {
        let time = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map_err(|e| e.to_string())?;
        let mut stamp = 116444736000000000u64 + (time.as_nanos() / 100) as u64;
        if let Some((kind, bytes)) = value(raw, "SettingsRevision") {
            if *kind != REG_QWORD || bytes.len() != 8 {
                return Err("Unknown SettingsRevision format.".into());
            }
            if bytes[..] == stamp.to_le_bytes() {
                stamp += 1
            }
        }
        changes.insert(
            "SettingsRevision".into(),
            (REG_QWORD, stamp.to_le_bytes().to_vec()),
        );
    }
    Ok(changes)
}
