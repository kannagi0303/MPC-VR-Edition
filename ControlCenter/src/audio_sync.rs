//! Three-way merge of AR's decoded settings. No registry or UI dependencies.
use crate::config::Field;

pub fn driver(key: &str) -> Option<usize> {
    key.strip_prefix("Driver")?.parse().ok()
}

pub fn hidden(key: &str, linked: bool, count: usize) -> bool {
    linked && matches!(key, "RightDistance" | "RightToe") || driver(key).is_some_and(|n| n >= count)
}

// An invalid editor that is no longer visible must not lock the unit selector.
pub fn length_for_units(
    key: &str,
    raw: f64,
    linked: bool,
    count: usize,
    saved: f64,
    effective: f64,
) -> f64 {
    if raw.is_finite() || !hidden(key, linked, count) {
        raw
    } else if driver(key).is_some() {
        saved
    } else {
        effective
    }
}

pub fn symmetric(fields: &[Field], values: &[f64]) -> bool {
    fields
        .iter()
        .position(|f| f.key == "LeftDistance")
        .is_some_and(|i| {
            values.len() > i + 4 && values[i] == values[i + 1] && values[i + 3] == values[i + 4]
        })
}

fn same(key: &str, a: f64, b: f64) -> bool {
    a == b || matches!(key, "LeftDistance" | "RightDistance") && (a - b).abs() < 1e-9
}

// Capture both sides before editing the left, since linked right controls
// read through the left editor. A change in driver count also owns the slots
// it removes, even when a removed driver's default diameter equals its old one.
pub fn merge(
    fields: &[Field],
    before: &[f64],
    local: &mut [f64],
    saved: &[f64],
    conflicts: &mut Vec<usize>,
) {
    let count = fields.iter().position(|f| f.key == "DriverCount").unwrap();
    let end = fields
        .iter()
        .rposition(|f| driver(f.key).is_some())
        .unwrap()
        + 1;
    let local_count = if local[count].is_finite() {
        local[count] as usize
    } else {
        before[count] as usize
    };
    let drivers = count + 1..end;
    for i in drivers.clone().skip(local_count) {
        local[i] = fields[i].default;
    }
    // A native insertion can shift indices. Treat competing changes to the
    // driver list as one conflict, like CalibrationPageSync::merge.
    let collision = (local[count] != before[count]
        && saved[drivers.clone()] != before[drivers.clone()])
        || (saved[count] != before[count] && local[drivers.clone()] != before[drivers.clone()])
        || (local[count] != before[count] && saved[count] != before[count]);
    let keep_group =
        (collision || conflicts.contains(&count)) && local[count..end] != saved[count..end];
    if keep_group {
        conflicts.retain(|&i| !(count..end).contains(&i));
        conflicts.push(count);
    }
    for (i, f) in fields.iter().enumerate() {
        if keep_group && (count..end).contains(&i) {
            continue;
        }
        if same(f.key, local[i], before[i]) || same(f.key, local[i], saved[i]) {
            local[i] = saved[i];
        } else if !same(f.key, saved[i], before[i]) && !conflicts.contains(&i) {
            conflicts.push(i);
        }
    }
    conflicts.retain(|&i| (i == count && keep_group) || !same(fields[i].key, local[i], saved[i]));
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn alternating_saves_round_trip_through_native_codec() {
        use crate::{audio, config::Raw};
        let f = audio::fields();
        let mut raw = Raw::new();
        let cold = audio::decode(&raw, &f).unwrap();
        let mut first: Vec<_> = f.iter().map(|f| f.default).collect();
        first[19] = 64.;
        raw.extend(audio::encode(&raw, &f, &cold, &first).unwrap());
        let base = audio::decode(&raw, &f).unwrap();
        let mut native = base.clone();
        native[13] = 112.12345678;
        native[14] = 121.23456789;
        native[31] = 6.;
        assert_eq!(base[84], 0.);
        native[84] = 1.;
        let mut local = base.clone();
        local[83] = 9.;
        local[7] = 75.;
        raw.extend(audio::encode(&raw, &f, &base, &native).unwrap());
        let latest = audio::decode(&raw, &f).unwrap();
        let mut conflicts = vec![];
        merge(&f, &base, &mut local, &latest, &mut conflicts);
        assert!(conflicts.is_empty());
        assert_eq!(latest[7], base[7]);
        assert_eq!(latest[83], base[83]);
        raw.extend(audio::encode(&raw, &f, &latest, &local).unwrap());
        let decoded = audio::decode(&raw, &f).unwrap();
        assert_eq!(decoded[31], 6.);
        assert_eq!(decoded[83], 9.);
        assert_eq!(decoded[84], 1.);
        assert_eq!(decoded[7], 75.);
        assert_eq!(&decoded[13..15], &latest[13..15]);
        assert!(
            audio::encode(&raw, &f, &decoded, &decoded)
                .unwrap()
                .is_empty()
        );
    }
    #[test]
    fn external_apply_preserves_edits_and_identifies_collisions() {
        let f = crate::audio::fields();
        let base: Vec<_> = f.iter().map(|f| f.default).collect();
        let mut saved = base.clone();
        let mut local = base.clone();
        let mut conflicts = vec![];
        saved[4] = 0.;
        local[5] = 35.;
        saved[14] += 2.;
        assert!(symmetric(&f, &local));
        merge(&f, &base, &mut local, &saved, &mut conflicts);
        assert_eq!(&local[4..6], &[0., 35.]);
        assert!(!symmetric(&f, &local));
        assert!(conflicts.is_empty());
        let mut newer = saved.clone();
        newer[5] = 55.;
        merge(&f, &saved, &mut local, &newer, &mut conflicts);
        assert_eq!(conflicts, [5]);
        assert_eq!(local[5], 35.);
        let mut last = newer.clone();
        last[5] = 35.;
        merge(&f, &newer, &mut local, &last, &mut conflicts);
        assert!(conflicts.is_empty());
    }
    #[test]
    fn hidden_edits_and_driver_removal() {
        let f = crate::audio::fields();
        let base: Vec<_> = f.iter().map(|f| f.default).collect();
        let mut saved = base.clone();
        let mut local = base.clone();
        let mut conflicts = vec![];
        assert!(hidden("RightDistance", true, 2));
        assert!(hidden("Driver2", false, 2));
        assert!(!hidden("Driver1", true, 2));
        assert_eq!(
            length_for_units("RightDistance", f64::NAN, true, 2, 116., 118.),
            118.
        );
        assert_eq!(
            length_for_units("Driver2", f64::NAN, false, 2, 24., f64::NAN),
            24.
        );
        assert!(length_for_units("Driver1", f64::NAN, false, 2, 11., f64::NAN).is_nan());
        saved[19] = 2.;
        local[22] = 28.;
        merge(&f, &base, &mut local, &saved, &mut conflicts);
        assert_eq!(conflicts, [19]);
        assert_eq!(local[19], 3.);
        assert_eq!(local[22], 28.);
    }
}
