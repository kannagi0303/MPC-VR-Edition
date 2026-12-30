// Global renderer preferences only. See VideoRenderer.cpp, IVideoRenderer.h,
// Edition/{SettingsExtension.inc,SettingsRegistry.cpp} and Mfg/SettingsScope.h.
// Do not write preset subkeys, retired Plus options, DLL paths or private tuning.
use crate::config::{Field, Kind, Raw};

pub const KEY: &str = r"Software\MPC-VR-MFG";
const DWORD: u32 = 4;
#[cfg(test)]
pub fn control_fields(research: bool) -> Vec<Field> {
    crate::schema::bundled(0, research)
}

// Codec regression coverage for upstream preferences outside CC's public surface.
#[cfg(test)]
fn fields() -> Vec<Field> {
    use Kind::{Choice as C, Number as N, Toggle as T};
    let f = |group, key, label, default: i32, kind| Field {
        key,
        group,
        label,
        default: default as f64,
        kind,
        rules: Default::default(),
    };
    let core = "Renderer";
    let vp = "Video Processor";
    let sc = "Scaling";
    let hdr = "HDR";
    let sdr = "HDR to SDR";
    let pres = "Presentation";

    let mut fields = control_fields(true);
    fields.extend([
        f(
            core,
            "ResizeStatistics",
            "Statistics font",
            0,
            C(&[(0, "Fixed"), (1, "Scale with window")]),
        ),
        f(core, "UseD3D11", "Use Direct3D 11", 1, T),
        f(
            core,
            "TextureFormat",
            "Texture format",
            0,
            C(&[
                (0, "Auto"),
                (8, "8-bit"),
                (10, "10-bit"),
                (16, "16-bit float"),
            ]),
        ),
        f(core, "Dither", "Dithering", 1, T),
        f(vp, "VPEnableNV12", "NV12", 1, T),
        f(vp, "VPEnableP01x", "P010 / P016", 1, T),
        f(vp, "VPEnableYUY2", "YUY2", 1, T),
        f(vp, "VPEnableOther", "Other formats", 1, T),
        f(
            vp,
            "VPDeinterlacing",
            "Deinterlacing",
            1,
            C(&[(0, "Off"), (1, "On"), (2, "Hack future frames")]),
        ),
        f(vp, "DoubleFramerateDeinterlace", "Double frame rate", 1, T),
        f(vp, "DeinterlaceBlend", "Deinterlace blend", 0, T),
        f(vp, "VPRTXVideoHDR", "RTX Video HDR", 0, T),
        f(
            sc,
            "ChromaUpsampling",
            "Chroma upsampling",
            2,
            C(&[(0, "Nearest"), (1, "Bilinear"), (2, "Catmull-Rom")]),
        ),
        f(
            sc,
            "Upscaling",
            "Upscaling",
            5,
            C(&[
                (0, "Nearest"),
                (1, "Mitchell"),
                (2, "Catmull-Rom"),
                (3, "Lanczos2"),
                (4, "Lanczos3"),
                (5, "Jinc2m"),
            ]),
        ),
        f(
            sc,
            "Downscaling",
            "Downscaling",
            2,
            C(&[
                (0, "Box"),
                (1, "Bilinear"),
                (2, "Hamming"),
                (3, "Bicubic"),
                (4, "Bicubic sharp"),
                (5, "Lanczos"),
            ]),
        ),
        f(sc, "InterpolateAt50pct", "Interpolate at 50%", 1, T),
        f(
            pres,
            "SwapEffect",
            "Swap effect",
            1,
            C(&[(0, "Discard"), (1, "Flip")]),
        ),
        f(pres, "ExclusiveFullscreen", "Exclusive fullscreen", 0, T),
        f(pres, "VBlankBeforePresent", "VBlank before Present", 0, T),
        f(
            pres,
            "AdjustPresentationTime",
            "Adjust presentation time",
            1,
            T,
        ),
        f(
            pres,
            "ReinitWhenChangingDisplay",
            "Reinitialize on display change",
            0,
            T,
        ),
        f(hdr, "HdrPreferDoVi", "Prefer Dolby Vision", 0, T),
        f(
            hdr,
            "HdrPassthrough",
            "HDR output",
            1,
            C(&[(0, "Ignore"), (1, "Passthrough"), (2, "Tone map")]),
        ),
        f(
            hdr,
            "HdrLocalToneMappingType",
            "Tone mapping method",
            1,
            C(&[
                (1, "ACES"),
                (2, "Reinhard"),
                (3, "Hable"),
                (4, "Mobius"),
                (5, "BT2390"),
                (7, "Spline"),
            ]),
        ),
        f(hdr, "HdrLocalMeasurePeak", "Measure peak", 0, T),
        f(
            hdr,
            "HdrDoviToneMappingType",
            "Dolby Vision tone mapping",
            6,
            C(&[(0, "Same as HDR"), (6, "ST 2094-10")]),
        ),
        f(
            hdr,
            "HdrDisplayNits",
            "HDR display (nits)",
            1000,
            N(100., 10000., 1.),
        ),
        f(
            hdr,
            "HdrToggleDisplay",
            "Switch display HDR",
            0,
            C(&[
                (0, "Off"),
                (1, "On · fullscreen"),
                (2, "On"),
                (3, "On/off · fullscreen"),
                (4, "On/off"),
            ]),
        ),
        f(
            hdr,
            "HdrOsdBrightness",
            "HDR OSD brightness",
            0,
            N(0., 2., 1.),
        ),
        f(sdr, "ConvertToSdr", "Convert to SDR", 1, T),
        f(
            sdr,
            "SdrToneMappingType",
            "SDR tone mapping",
            1,
            C(&[(0, "Fixed"), (1, "Metadata"), (2, "Measured")]),
        ),
        f(
            sdr,
            "DisplayNits",
            "SDR display (nits)",
            125,
            N(25., 400., 5.),
        ),
    ]);
    fields
}

fn entry<'a>(raw: &'a Raw, key: &str) -> Option<&'a (u32, Vec<u8>)> {
    raw.get(key).or_else(|| {
        raw.iter()
            .find(|(k, _)| k.eq_ignore_ascii_case(key))
            .map(|(_, v)| v)
    })
}
pub(crate) fn read(raw: &Raw, key: &str) -> Option<u32> {
    let (ty, bytes) = entry(raw, key)?;
    if *ty != DWORD {
        return None;
    }
    Some(u32::from_le_bytes(bytes.as_slice().try_into().ok()?))
}

fn legacy_color(raw: &Raw) -> u32 {
    let get = |name| read(raw, name);
    if let Some(on) = get("VideoEnhancement").filter(|&x| x <= 1) {
        return on * 100;
    }
    let enabled = get("SvdLutStrength")
        .filter(|&x| x <= 200)
        .or_else(|| get("SvdLut"))
        .unwrap_or(0)
        != 0;
    let mode = get("SvdLutMode");
    let preferred = get("PreferredColors");
    let skin = get("SkinTones");
    if mode.is_none() && preferred.is_none() && skin.is_none() && !enabled {
        return 100;
    }
    let lut = match mode.unwrap_or(0) {
        0 => enabled,
        1 | 2 => get("SvdLutBStrength").unwrap_or(200) != 0,
        _ => false,
    };
    if lut || preferred == Some(1) || skin == Some(1) {
        100
    } else {
        0
    }
}

fn valid(f: &Field, v: i32) -> bool {
    match &f.kind {
        Kind::Toggle => matches!(v, 0 | 1),
        Kind::Choice(items) => items.iter().any(|&(id, _)| id == v),
        Kind::Number(min, max, _) => *min <= v as f64 && v as f64 <= *max,
    }
}

pub fn decode(raw: &Raw, fields: &[Field]) -> Result<Vec<f64>, String> {
    let get = |name| read(raw, name);
    let legacy = legacy_color(raw);
    let vp = get("VPSuperResolution");
    let badge = get("ShowEditionOSD")
        .or_else(|| get("ShowFeatureBadges"))
        .unwrap_or(1)
        != 0;
    Ok(fields
        .iter()
        .map(|f| {
            let n = get(f.key);
            let d = f.default as u32;
            let value = match f.key {
                "ResearchDepthMode" if entry(raw, f.key).is_some() => {
                    n.filter(|v| *v <= 3).unwrap_or(3)
                }
                "MfgMultiplier" => u32::from(matches!(n, Some(2..=7))),
                // PropPage.cpp IDC_COMBO10 gives passthrough priority. The
                // local method stays saved even when tone mapping is off.
                "HdrPassthrough" => {
                    if n.unwrap_or(1) != 0 {
                        1
                    } else if get("HdrLocalToneMapping").unwrap_or(0) != 0 {
                        2
                    } else {
                        0
                    }
                }
                "VPSuperResolution" => match vp {
                    Some(5) => 4,
                    Some(6) => 0,
                    _ => vp.unwrap_or(0),
                },
                "DlssSRSourceLimit" => {
                    let limit = n.unwrap_or_else(|| {
                        if get("DlssSRUpscaling").unwrap_or(0) != 0 {
                            4
                        } else {
                            0
                        }
                    });
                    if vp == Some(6) && !(1..=4).contains(&limit) {
                        4
                    } else {
                        limit
                    }
                }
                "ColorEnhancementStrength" | "MemoryColorStrength" | "SkinToneStrength" => {
                    n.filter(|&x| x <= 100).unwrap_or(legacy)
                }
                "AdaptiveToneStrength" => n.filter(|&x| x <= 100).unwrap_or_else(|| {
                    if get("AdaptiveTone") == Some(0) {
                        0
                    } else {
                        100
                    }
                }),
                "PlaybackBadgeCorner" => {
                    if badge {
                        n.filter(|x| (1..=4).contains(x)).unwrap_or(1)
                    } else {
                        0
                    }
                }
                "JvrVerticalFraming" => {
                    return n
                        .filter(|&x| x <= 120)
                        .map(|n| n as f64 - 60.)
                        .or_else(|| {
                            get("JvrVerticalPosition")
                                .filter(|&x| x <= 60)
                                .map(|n| n as f64 - 30.)
                        })
                        .unwrap_or(0.);
                }
                "HdrDoviToneMappingType" => {
                    if n == Some(0) {
                        0
                    } else {
                        6
                    }
                }
                "Upscaling" if matches!(n, Some(6..=11)) => 2,
                "HdrToggleDisplay" if matches!(n, Some(5..)) => 2,
                _ if matches!(&f.kind, Kind::Toggle) => u32::from(n.unwrap_or(d) != 0),
                _ => n.unwrap_or(d),
            };
            if valid(f, value as i32) {
                value as f64
            } else {
                f.default
            }
        })
        .collect())
}

pub fn encode(raw: &Raw, fields: &[Field], before: &[f64], after: &[f64]) -> Result<Raw, String> {
    if fields.len() != before.len() || before.len() != after.len() {
        return Err("Video settings layout changed.".into());
    }
    let mut patch = Raw::new();
    let mut put = |key: &str, n: u32| -> Result<(), String> {
        if entry(raw, key).is_some() && read(raw, key).is_none() {
            return Err(format!("Unexpected type for {key}. No changes saved."));
        }
        if read(raw, key) != Some(n) {
            patch.insert(key.to_string(), (DWORD, n.to_le_bytes().to_vec()));
        }
        Ok(())
    };
    for ((f, &old), &new) in fields.iter().zip(before).zip(after) {
        if old == new {
            continue;
        }
        let id = new.round() as i32;
        if !new.is_finite() || !valid(f, id) {
            return Err(format!("Invalid value for {}.", f.label));
        }
        let n = id as u32;
        match f.key {
            "MfgMultiplier" => put(f.key, n * 7)?,
            "HdrPassthrough" => {
                put(f.key, u32::from(n == 1))?;
                put("HdrLocalToneMapping", u32::from(n == 2))?;
            }
            "PlaybackBadgeCorner" => {
                put(f.key, n)?;
                put("ShowEditionOSD", u32::from(n != 0))?
            }
            "ShowFeatureBadges" => {
                // Decouple legacy OSD visibility before changing the statistics toggle.
                if read(raw, "ShowEditionOSD").is_none()
                    && !fields
                        .iter()
                        .enumerate()
                        .any(|(i, f)| f.key == "PlaybackBadgeCorner" && before[i] != after[i])
                {
                    put(
                        "ShowEditionOSD",
                        u32::from(read(raw, f.key).unwrap_or(1) != 0),
                    )?;
                }
                put(f.key, n)?;
            }
            "JvrVerticalFraming" => put(f.key, (id + 60) as u32)?,

            _ => put(f.key, n)?,
        }
    }
    // A legacy VP selector of 6 implicitly enabled SR. Materialize the current
    // DLSS choice if either selector changes, without disturbing normal VSR.
    let legacy_sr = read(raw, "VPSuperResolution") == Some(6);
    let index = |key: &str| fields.iter().position(|f| f.key == key);
    if let (Some(sr), Some(vp)) = (index("DlssSRSourceLimit"), index("VPSuperResolution")) {
        if before[sr] != after[sr] || (legacy_sr && before[vp] != after[vp]) {
            let n = after[sr].round() as u32;
            put("DlssSRSourceLimit", n)?;
            put("DlssSRUpscaling", u32::from(n != 0))?;
            put("DlssSRDlaa", u32::from(n != 0))?;
            if legacy_sr {
                put("VPSuperResolution", after[vp] as u32)?;
            }
        }
    }
    Ok(patch)
}
