// The renderer owns its offline storage codec. Link it without loading the DirectShow filter.
include!("../../AudioRenderer/Source/Calibration/ControlStorage.rs");

type Plot = ([f64; 7], [[f64; 121]; 2]);

#[derive(Clone, Copy, Default, PartialEq, Eq)]
pub struct PlotRate(pub Option<u32>);

impl PlotRate {
    fn hz(self) -> u32 {
        self.0.unwrap_or(48_000)
    }

    // The same upper limit drives the native sampling grid and the CC axis.
    pub fn limit(self) -> f64 {
        (self.hz() as f64 * 0.5).min(20_000.)
    }

    pub fn caption(self) -> String {
        let source = if self.0.is_some() { "AR" } else { "Fallback" };
        format!("{source} {} kHz", self.hz() as f64 / 1000.)
    }
}
unsafe extern "C" {
    fn mpc_audio_plot(
        blob: *const u8,
        mode: u32,
        rate: u32,
        limit: f64,
        geometry: *mut f64,
        curves: *mut [f64; 121],
    ) -> i32;
}

// Validate once before publishing a draft. Keep labels and curves tied to
// the same accepted calibration, even across plot mode or sample rate changes.
#[derive(Default)]
pub struct PlotCache {
    accepted: Option<(Playback, Vec<f64>)>,
    plot: std::cell::RefCell<Option<(usize, u32, Plot)>>,
    pub invalid: bool,
}

fn checked(raw: &Raw, fields: &[Field], values: &mut [f64]) -> Option<Playback> {
    if !values.iter().all(|v| v.is_finite()) {
        return None;
    }
    let mut playback = Playback::read(raw, fields).ok()?;
    playback.transform(&mut [0; 2], values, 2).ok()?;
    Some(playback)
}

pub fn placement_hints(
    raw: &Raw,
    fields: &[Field],
    values: &[f64],
    linked: bool,
    inches: bool,
    last: Option<usize>,
) -> crate::speaker_limits::Hints {
    let Ok(base) = Playback::read(raw, fields) else {
        return Default::default();
    };
    crate::speaker_limits::Hints::for_draft(&base.0, fields, values, linked, inches, last)
}

impl PlotCache {
    pub fn stage(
        &mut self,
        raw: &Raw,
        fields: &[Field],
        before: &[f64],
        mut values: Vec<f64>,
    ) -> bool {
        let playback = checked(raw, fields, &mut values);
        self.invalid = playback.is_none();
        if let Some(playback) = playback {
            if self
                .accepted
                .as_ref()
                .is_none_or(|(last, _)| last != &playback)
            {
                self.plot.get_mut().take();
            }
            self.accepted = Some((playback, values));
        } else if self.accepted.is_none() {
            let mut saved = before.to_vec();
            if let Some(playback) = checked(raw, fields, &mut saved) {
                self.accepted = Some((playback, saved));
            }
        }
        !self.invalid
    }

    pub fn values(&self) -> Option<&[f64]> {
        self.accepted.as_ref().map(|(_, values)| values.as_slice())
    }

    pub fn estimate(&self, mode: usize, rate: PlotRate) -> Option<Plot> {
        let (playback, _) = self.accepted.as_ref()?;
        let mut cache = self.plot.borrow_mut();
        if let Some((selection, hz, plot)) = cache.as_ref()
            && *selection == mode
            && *hz == rate.hz()
        {
            return Some(*plot);
        }
        let mut plot = ([0.; 7], [[0.; 121]; 2]);
        // Fixed PlaybackV5 input and caller-owned buffers match AudioControlCodec.cpp.
        if unsafe {
            mpc_audio_plot(
                playback.0.as_ptr(),
                mode as u32,
                rate.hz(),
                rate.limit(),
                plot.0.as_mut_ptr(),
                plot.1.as_mut_ptr(),
            )
        } != 0
        {
            return None;
        }
        *cache = Some((mode, rate.hz(), plot));
        Some(plot)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    fn index(f: &[Field], key: &str) -> usize {
        f.iter().position(|v| v.key == key).unwrap()
    }

    #[test]
    fn response_tracks_rate_and_restores_fallback() {
        let fields = fields();
        let raw = Raw::new();
        let values = decode(&raw, &fields).unwrap();
        let mut cache = PlotCache::default();
        assert!(cache.stage(&raw, &fields, &values, values.clone()));
        let render = |mode, hz| cache.estimate(mode, PlotRate(hz)).unwrap();
        let reference = render(0, None);
        assert_eq!(render(0, Some(48000)), reference);
        assert_ne!(PlotRate(None).caption(), PlotRate(Some(48000)).caption());
        assert_eq!(PlotRate(Some(44100)).caption(), "AR 44.1 kHz");
        assert_eq!(PlotRate(Some(32000)).limit(), 16000.);
        assert_eq!(PlotRate(Some(44100)).limit(), 20000.);
        for hz in [32000, 44100, 48000, 88200, 96000, 192000] {
            let (geometry, eq) = render(0, Some(hz));
            assert_eq!(geometry, reference.0);
            if hz != 48000 {
                assert!(
                    eq[0]
                        .iter()
                        .zip(reference.1[0])
                        .any(|(a, b)| (a - b).abs() > 1e-5)
                );
            }
            let off = render(1, Some(hz)).1;
            let after = render(2, Some(hz)).1;
            for ch in 0..2 {
                if hz == 32000 {
                    assert!(eq[ch][120].abs() < 1e-9);
                }
                for i in 0..121 {
                    assert!((eq[ch][i] + off[ch][i] - after[ch][i]).abs() < 1e-9);
                }
            }
        }
        assert_eq!(render(0, None), reference);
        assert!(cache.estimate(0, PlotRate(Some(0))).is_none());
    }

    #[test]
    fn invalid_layout_holds_diagram_labels_and_curves_until_repaired() {
        let fields = fields();
        let raw = Raw::new();
        let before = decode(&raw, &fields).unwrap();
        let mut good = before.clone();
        good[13] = 120.;
        let mut cache = PlotCache::default();
        let rate = PlotRate(Some(44100));
        assert!(cache.stage(&raw, &fields, &before, good.clone()));
        let original = cache.estimate(0, rate).unwrap();
        let mut draft = good.clone();
        draft[12] = 262.;
        assert!(!cache.stage(&raw, &fields, &before, draft.clone()));
        assert!(cache.invalid);
        assert!(encode(&raw, &fields, &before, &draft).is_err());
        assert_eq!(cache.values().unwrap(), good);
        assert_eq!(cache.estimate(0, rate), Some(original));
        let other = cache.estimate(2, PlotRate(Some(96000))).unwrap();
        assert_eq!(other.0, original.0);
        assert_ne!(other.1, original.1);
        assert_eq!(cache.estimate(0, rate), Some(original));
        let mut first = PlotCache::default();
        assert!(!first.stage(&raw, &fields, &before, draft.clone()));
        assert_eq!(first.values().unwrap(), before);
        draft[13] = f64::NAN;
        assert!(!cache.stage(&raw, &fields, &before, draft.clone()));
        assert_eq!(cache.values().unwrap(), good);
        draft[13] = 150.;
        assert!(cache.stage(&raw, &fields, &before, draft.clone()));
        assert!(!cache.invalid);
        assert_eq!(cache.values().unwrap(), draft);
        assert_ne!(cache.estimate(0, rate).unwrap(), original);
        assert!(encode(&raw, &fields, &before, &draft).is_ok());
    }

    #[test]
    fn calibration_is_independent_of_saved_geometry() {
        let f = fields();
        let mut raw = Raw::new();
        let defaults = decode(&raw, &f).unwrap();
        assert_eq!(f[84].default, 0.);
        assert_eq!(defaults[84], 0.);
        let mut custom = defaults.clone();
        custom[13] = 113.5;
        raw.extend(encode(&raw, &f, &defaults, &custom).unwrap());
        assert!(!raw.contains_key("SpeakerCalibration"));
        let off = decode(&raw, &f).unwrap();
        assert_eq!(off[84], 0.);
        let mut on = off.clone();
        on[84] = 1.;
        let patch = encode(&raw, &f, &off, &on).unwrap();
        assert_eq!(patch.len(), 2);
        assert!(patch.contains_key("SpeakerCalibration"));
        assert!(patch.contains_key("SettingsRevision"));
        assert!(!patch.contains_key("PlaybackV5"));
        raw.extend(patch);
        assert_eq!(decode(&raw, &f).unwrap(), on);
        assert_eq!(decode(&raw, &f[..84]).unwrap(), &off[..84]);
        let patch = encode(&raw, &f, &on, &off).unwrap();
        assert!(!patch.contains_key("PlaybackV5"));
        raw.extend(patch);
        assert_eq!(decode(&raw, &f).unwrap(), off);
    }

    #[test]
    fn missing_keys_and_defaults_are_distinct() {
        let f = fields();
        let raw = Raw::new();
        let cold = decode(&raw, &f).unwrap();
        assert_eq!(
            &cold[..12],
            &[1., -1., 1., 50., 1., 100., 0., 50., 0., 40., 0., 40.]
        );
        assert_eq!(&cold[COUNT..COUNT + 4], &[3., 4., 11., 24.]);
        assert_eq!(cold[TRIANGLE], 162.);
        assert!((cold[TRIANGLE + 1] - 13285f64.sqrt()).abs() < 1e-10);
        assert!(encode(&raw, &f, &cold, &cold).unwrap().is_empty());
        let defaults = f.iter().map(|v| v.default).collect::<Vec<_>>();
        let patch = encode(&raw, &f, &cold, &defaults).unwrap();
        assert_eq!(route(&patch, "StereoRoom", 6).unwrap(), 2);
        assert_eq!(route(&patch, "RearRelative", 17).unwrap(), 14);
        assert_eq!(patch["SettingsRevision"].0, REG_QWORD);
        assert_eq!(patch["SettingsRevision"].1.len(), 8);
        assert_eq!(decode(&patch, &f).unwrap(), defaults);
    }

    #[test]
    fn consecutive_apply_preserves_distances() {
        let f = fields();
        let mut raw = Raw::new();
        let mut a = decode(&raw, &f).unwrap();
        let mut b = a.clone();
        b[13] = 111.37;
        b[14] = 122.91;
        raw.extend(encode(&raw, &f, &a, &b).unwrap());
        a.clone_from(&b);
        a[5] = 45.;
        raw.extend(encode(&raw, &f, &b, &a).unwrap());
        let result = decode(&raw, &f).unwrap();
        assert_eq!(result[5], 45.);
        for i in [13, 14] {
            assert!((result[i] - b[i]).abs() < 1e-9);
        }
    }

    #[test]
    fn reset_custom_speakers_and_reapply() {
        let f = fields();
        let mut raw = Raw::new();
        let initial = decode(&raw, &f).unwrap();
        let mut custom = initial.clone();
        custom[TRIANGLE..TRIANGLE + 3].copy_from_slice(&[150., 110., 120.]);
        custom[COUNT] = 4.;
        custom[COUNT + 4] = 15.;
        custom[index(&f, "CinemaStrength")] = 30.;
        raw.extend(encode(&raw, &f, &initial, &custom).unwrap());
        let before = decode(&raw, &f).unwrap();
        let defaults: Vec<_> = f.iter().map(|v| v.default).collect();
        let pending = encode(&raw, &f, &before, &defaults).unwrap();
        assert_eq!(decode(&raw, &f).unwrap(), before);
        raw.extend(pending);
        assert_eq!(decode(&raw, &f).unwrap(), defaults);
        assert!(encode(&raw, &f, &defaults, &defaults).unwrap().is_empty());
    }

    #[test]
    fn single_effect_edit_preserves_legacy_and_hidden_bytes() {
        let f = fields();
        for (name, version, size) in [
            ("LayoutV1", 1, 592),
            ("PlaybackV2", 2, 600),
            ("PlaybackV3", 3, 624),
            ("PlaybackV4", 4, 632),
            ("PlaybackV5", 5, 640),
        ] {
            let mut p = Playback::read(&Raw::new(), &f).unwrap();
            p.put(596, version);
            p.number(56, -11.123456);
            p.number(576, 77.);
            if version >= 4 {
                p.put(624, 3)
            }
            let raw = Raw::from([
                (name.to_owned(), (REG_BINARY, p.0[..size].to_vec())),
                ("OtherSetting".into(), (REG_BINARY, vec![1, 2])),
            ]);
            let before = decode(&raw, &f).unwrap();
            let mut next = before.clone();
            next[index(&f, "FullBand")] = 1.;
            let patch = encode(&raw, &f, &before, &next).unwrap();
            assert_eq!(patch.len(), 2);
            p.put(596, 5);
            p.put(628, 142);
            assert_eq!(patch["PlaybackV5"].1, p.0.to_vec());
            assert_eq!(decode(&patch, &f).unwrap(), next);
        }
    }

    #[test]
    fn route_and_asymmetric_triangle_roundtrip() {
        let f = fields();
        let raw = Raw::from([(
            "RearRelative".into(),
            (REG_DWORD, 4u32.to_le_bytes().to_vec()),
        )]);
        let before = decode(&raw, &f).unwrap();
        let mut next = before.clone();
        next[1] = 1.;
        let patch = encode(&raw, &f, &before, &next).unwrap();
        assert_eq!(route(&patch, "StereoRoom", 6).unwrap(), 6);
        assert!(!patch.contains_key("PlaybackV5"));
        next[0] = 3.;
        for (key, v) in [
            ("LeftDistance", 130.),
            ("RightDistance", 110.),
            ("EarHeight", -3.),
            ("DriverCount", 4.),
            ("Driver3", 9.5),
        ] {
            next[index(&f, key)] = v;
        }
        let patch = encode(&raw, &f, &before, &next).unwrap();
        let restored = decode(&patch, &f).unwrap();
        assert!(restored.iter().zip(next).all(|(a, b)| (a - b).abs() < 1e-9));
    }

    #[test]
    fn reject_unknown_and_invalid_data() {
        let f = fields();
        for raw in [
            Raw::from([("playbackV6".into(), (REG_BINARY, vec![0; 640]))]),
            Raw::from([("PlaybackV5".into(), (REG_BINARY, vec![0; 639]))]),
            Raw::from([("PlaybackV5".into(), (REG_BINARY, vec![0; 640]))]),
            Raw::from([(
                "StereoRoom".into(),
                (REG_DWORD, 7u32.to_le_bytes().to_vec()),
            )]),
        ] {
            assert!(decode(&raw, &f).is_err())
        }
        let raw = Raw::new();
        let before = decode(&raw, &f).unwrap();
        for (key, value) in [
            ("Spacing", 1000.),
            ("DriverCount", 0.),
            ("DriverCount", 65.),
            ("EarHeight", f64::NAN),
            ("LeftToe", 91.),
        ] {
            let mut next = before.clone();
            next[index(&f, key)] = value;
            assert!(encode(&raw, &f, &before, &next).is_err())
        }
    }
}
