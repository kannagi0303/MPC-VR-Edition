// The renderer owns its offline storage codec. Link it without loading the DirectShow filter.
include!("../../VideoRenderer/Source/Edition/ControlStorage.rs");

#[cfg(test)]
mod tests {
    use super::*;
    fn idx(fields: &[Field], key: &str) -> usize {
        fields.iter().position(|f| f.key == key).unwrap()
    }
    fn values(input: &[(&str, u32)]) -> Raw {
        input
            .iter()
            .map(|(k, v)| (k.to_string(), (DWORD, v.to_le_bytes().to_vec())))
            .collect()
    }

    #[test]
    fn depth_routes_preserve_explicit_off() {
        let fields = control_fields(true);
        let i = idx(&fields, "ResearchDepthMode");
        assert_eq!(decode(&Raw::new(), &fields).unwrap()[i], 0.);
        assert_eq!(
            idx(&fields, "ShowDepthOverlay"),
            idx(&fields, "ShowMfgMotion") + 1
        );
        assert!(
            control_fields(false)
                .iter()
                .all(|f| !matches!(f.key, "ShowDepthOverlay" | "ResearchDepthMode"))
        );
        for mode in [0u32, 1, 2, 3, 99] {
            let data = Raw::from([(
                "ResearchDepthMode".into(),
                (DWORD, mode.to_le_bytes().to_vec()),
            )]);
            assert_eq!(decode(&data, &fields).unwrap()[i], mode.min(3) as f64);
        }
    }
    #[test]
    fn empty_matches_native_and_edition_defaults() {
        let f = fields();
        let d = decode(&Raw::new(), &f).unwrap();
        for (field, &value) in f.iter().zip(&d) {
            assert_eq!(value, field.default, "{}", field.key);
            assert!(valid(field, value as i32), "{}", field.key);
        }
        for (key, v) in [
            ("MfgMultiplier", 0.),
            ("UseD3D11", 1.),
            ("DlssSRSourceLimit", 0.),
            ("MemoryColorStrength", 100.),
            ("ResearchDepthMode", 0.),
            ("PlaybackBadgeCorner", 1.),
            ("JvrReprojection", 50.),
        ] {
            assert_eq!(d[idx(&f, key)], v)
        }
        assert!(encode(&Raw::new(), &f, &d, &d).unwrap().is_empty());
    }

    #[test]
    fn migrates_only_requested_values() {
        let f = fields();
        let raw = values(&[
            ("MfgMultiplier", 3),
            ("VPSuperResolution", 6),
            ("ShowFeatureBadges", 0),
            ("AdaptiveTone", 0),
            ("PreferredColors", 0),
            ("JvrVerticalPosition", 8),
            ("ForeignKey", 123),
        ]);
        let d = decode(&raw, &f).unwrap();
        for (k, v) in [
            ("MfgMultiplier", 1.),
            ("DlssSRSourceLimit", 4.),
            ("VPSuperResolution", 0.),
            ("PlaybackBadgeCorner", 0.),
            ("AdaptiveToneStrength", 0.),
            ("MemoryColorStrength", 0.),
            ("JvrVerticalFraming", -22.),
        ] {
            assert_eq!(d[idx(&f, k)], v, "{k}")
        }
        let mut new = d.clone();
        for (k, v) in [
            ("DlssSRSourceLimit", 0.),
            ("ShowFeatureBadges", 1.),
            ("JvrVerticalFraming", -50.),
        ] {
            new[idx(&f, k)] = v;
        }
        let patch = encode(&raw, &f, &d, &new).unwrap();
        for k in [
            "MfgMultiplier",
            "ForeignKey",
            "PreferredColors",
            "JvrVerticalPosition",
        ] {
            assert!(!patch.contains_key(k))
        }
        for (k, v) in [
            ("ShowEditionOSD", 0),
            ("DlssSRSourceLimit", 0),
            ("VPSuperResolution", 0),
            ("JvrVerticalFraming", 10),
        ] {
            assert_eq!(read(&patch, k), Some(v))
        }
        let mut saved = raw;
        saved.extend(patch);
        assert_eq!(decode(&saved, &f).unwrap(), new);
    }

    #[test]
    fn public_fields_roundtrip_independently() {
        let f = fields();
        let raw = values(&[("VPSuperResolution", 2)]);
        let d = decode(&raw, &f).unwrap();
        for (i, field) in f.iter().enumerate() {
            let alternatives = match field.kind {
                Kind::Toggle => vec![0., 1.],
                Kind::Choice(options) => options.iter().map(|o| o.0 as f64).collect(),
                Kind::Number(min, max, _) => vec![min, max],
            };
            for v in alternatives {
                let mut new = d.clone();
                new[i] = v;
                let patch = encode(&raw, &f, &d, &new).unwrap();
                if field.key == "MfgMultiplier" && v == 1. {
                    assert_eq!(read(&patch, field.key), Some(7));
                }
                let mut saved = raw.clone();
                saved.extend(patch);
                assert_eq!(decode(&saved, &f).unwrap(), new, "{}", field.key);
            }
        }
    }

    #[test]
    fn incompatible_types_are_preserved() {
        let f = fields();
        let mut raw = Raw::new();
        raw.insert("mfGpRESET".to_string(), (1, vec![0, 0]));
        let d = decode(&raw, &f).unwrap();
        let mut new = d.clone();
        new[idx(&f, "MfgPreset")] = 67.;
        assert!(encode(&raw, &f, &d, &new).is_err());
        let mut valid_change = d.clone();
        valid_change[idx(&f, "MfgMultiplier")] = 1.;
        assert_eq!(
            encode(&raw, &f, &d, &valid_change).unwrap(),
            values(&[("MfgMultiplier", 7)])
        );
    }
}
