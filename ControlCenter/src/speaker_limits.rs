//! Single-field repairs for AR's listening triangle. These are hints only.
//! The native PlaybackV5 codec decides whether a draft can be used.
use crate::{
    config::{Field, Kind},
    number::CM_PER_INCH,
};

// AudioControlSettings.h, validated in schema::parse.
pub const SPACING: usize = 12;
pub const LEFT: usize = 13;
pub const RIGHT: usize = 14;
pub const EAR: usize = 15;

unsafe extern "C" {
    fn mpc_audio_placement_hints(
        blob: *const u8,
        lengths: *const f64,
        bounds: *const f64,
        unit: f64,
        linked: i32,
        edited: i32,
        output: *mut u16,
    );
}

#[derive(Default)]
pub struct Hints([Option<String>; 3]);

impl Hints {
    pub fn get(&self, slot: usize) -> Option<&str> {
        self.0.get(slot.checked_sub(SPACING)?)?.as_deref()
    }

    pub fn for_draft(
        blob: &[u8; 640],
        fields: &[Field],
        v: &[f64],
        linked: bool,
        inches: bool,
        last: Option<usize>,
    ) -> Self {
        let lengths = &v[SPACING..=EAR];
        let mut bounds = [[0.; 2]; 3];
        for (range, field) in bounds.iter_mut().zip(&fields[SPACING..=RIGHT]) {
            let Kind::Number(lo, hi, _) = field.kind else {
                return Self::default();
            };
            *range = [lo, hi];
        }
        let unit = if inches { CM_PER_INCH } else { 1. };
        let edited = last
            .filter(|slot| (SPACING..=EAR).contains(slot))
            .map_or(-1, |slot| (slot - SPACING) as i32);
        let mut labels = [[0u16; 32]; 3];
        // Same four measurements, three field bounds and UTF-16 labels as the
        // native property page. The blob is an owned PlaybackV5 snapshot.
        unsafe {
            mpc_audio_placement_hints(
                blob.as_ptr(),
                lengths.as_ptr(),
                bounds.as_ptr().cast(),
                unit,
                linked.into(),
                edited,
                labels.as_mut_ptr().cast(),
            );
        }
        Self(labels.map(|label| {
            let end = label.iter().position(|&u| u == 0)?;
            (end > 0).then(|| String::from_utf16_lossy(&label[..end]))
        }))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{audio, config::Raw};

    fn hints(lengths: [f64; 4], linked: bool, inches: bool, last: usize) -> Hints {
        let fields = audio::fields();
        let raw = Raw::new();
        let mut values = audio::decode(&raw, &fields).unwrap();
        values[SPACING..=EAR].copy_from_slice(&lengths);
        let result = audio::placement_hints(&raw, &fields, &values, linked, inches, Some(last));
        assert_eq!(result.get(last), None);
        assert_eq!(values[SPACING..=EAR], lengths);
        result
    }

    #[test]
    fn symmetric_repairs_exclude_anchor_and_hidden_side() {
        let bad = [262., 115.2606, 115.2606, 0.];
        let h = hints(bad, true, false, SPACING);
        assert_eq!(h.get(LEFT), Some("≥ 132"));
        assert_eq!(h.get(RIGHT), None);
        assert_eq!(hints(bad, true, false, LEFT).get(SPACING), Some("≤ 230"));
        assert_eq!(hints(bad, true, true, SPACING).get(LEFT), Some("≥ 52"));
        assert_eq!(hints(bad, true, true, LEFT).get(SPACING), Some("≤ 90"));
        let good = hints([262., 131.004, 131.004, 0.], true, false, SPACING);
        assert!(good.0.iter().all(Option::is_none));
    }

    #[test]
    fn independent_sides_and_vertical_offset() {
        let h = hints([262., 115., 115.2606, 0.], false, false, SPACING);
        assert_eq!(h.get(LEFT), Some("147～377"));
        assert_eq!(h.get(RIGHT), Some("148～376"));
        for z in [-90., 90.] {
            let h = hints([162., 115., 115., z], true, false, EAR);
            assert_eq!(h.get(LEFT), Some("≥ 122"));
            assert_eq!(h.get(SPACING), Some("≤ 143"));
        }
        let h = hints([162., 110., 110., 120.], true, false, EAR);
        assert_eq!(h.get(SPACING), None);
        assert_eq!(h.get(LEFT), Some("≥ 145"));
    }

    #[test]
    fn narrow_intervals_and_extreme_depth() {
        let h = hints([10.35, 4., 1.001, 0.], false, false, SPACING);
        assert_eq!(h.get(LEFT), Some("= 10.4"));
        let h = hints([100., 5000., 5000., 0.], true, false, LEFT);
        assert_eq!(h.get(SPACING), Some("≥ 200"));
        let h = hints([1., 10000., 10000., 0.], true, false, LEFT);
        assert_eq!(h.get(SPACING), None);
    }
}
