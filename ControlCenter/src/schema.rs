//! P1 describes the UI. Registry codecs and the v1 live protocol remain independent.
//! One immutable catalog per renderer for the lifetime of the CC process.
use crate::config::{Field, Kind, Rules};
use std::sync::OnceLock;

// Old releases have no resource. Compile the same renderer-owned sources into CC
// for that case, and use their wire keys to guard the positional PlaybackV5 codec.
const LEGACY: [&str; 2] = [
    include_str!("../../VideoRenderer/Source/Edition/ControlSettings.v1.txt"),
    include_str!("../../AudioRenderer/Source/ControlSettings.v1.txt"),
];
const INVALID: &str = "Incompatible renderer settings. Update Control Center.";
static TABLES: [OnceLock<Result<Vec<Field>, String>>; 2] = [const { OnceLock::new() }; 2];

pub fn load(page: usize, depth: bool) -> Result<Vec<Field>, String> {
    let table = TABLES[page].get_or_init(|| {
        let text = match crate::resource::read(page)? {
            None if page == 1 => LEGACY[page].split("SpeakerCalibration|").next().unwrap(),
            None => LEGACY[page],
            // Field and GPUI menu labels are static. Bounded to two 64 KiB
            // descriptors per process. No DLL handle or pointer is retained.
            Some(data) => String::from_utf8(data).map_err(|_| INVALID)?.leak(),
        };
        parse(page, text)
    });
    Ok(visible(table.as_ref().map_err(Clone::clone)?, depth))
}

fn visible(fields: &[Field], depth: bool) -> Vec<Field> {
    fields
        .iter()
        .copied()
        .filter(|f| depth || !f.rules.depth)
        .collect()
}
pub fn bundled(page: usize, depth: bool) -> Vec<Field> {
    static BUNDLED: [OnceLock<Vec<Field>>; 2] = [const { OnceLock::new() }; 2];
    visible(
        BUNDLED[page].get_or_init(|| parse(page, LEGACY[page]).unwrap()),
        depth,
    )
}

fn number(s: &str) -> Result<f64, String> {
    s.parse::<f64>()
        .ok()
        .filter(|n| n.is_finite())
        .ok_or_else(|| INVALID.into())
}

fn field(line: &'static str) -> Result<Field, String> {
    let [key, group, label, value, ty, spec, requires, flags]: [&str; 8] = line
        .split('|')
        .collect::<Vec<_>>()
        .try_into()
        .map_err(|_| INVALID)?;
    if [key, group, label].iter().any(|s| s.trim().is_empty()) || line.chars().any(char::is_control)
    {
        return Err(INVALID.into());
    }
    let default = number(value)?;
    let mut rules = Rules {
        requires,
        ..Default::default()
    };
    for flag in flags.split(',') {
        match flag {
            "" => {}
            "hidden" => rules.hidden = true,
            "depth" => rules.depth = true,
            "preset" => rules.preset = true,
            _ => return Err(INVALID.into()),
        }
    }
    let kind = match ty {
        "toggle" if spec.is_empty() && (default == 0. || default == 1.) => Kind::Toggle,
        "number" => {
            let [lo, hi, unit, step]: [f64; 4] = spec
                .split(',')
                .map(number)
                .collect::<Result<Vec<_>, _>>()?
                .try_into()
                .map_err(|_| INVALID)?;
            if !(lo..=hi).contains(&default)
                || unit <= 0.
                || step <= 0.
                || (unit >= 1. && default.fract() != 0.)
            {
                return Err(INVALID.into());
            }
            rules.step = step;
            Kind::Number(lo, hi, unit)
        }
        "choice" => {
            let mut options = Vec::new();
            for pair in spec.split(';') {
                let (id, name) = pair.split_once('=').ok_or(INVALID)?;
                let id = id.parse::<i32>().map_err(|_| INVALID)?;
                if name.is_empty() || options.iter().any(|&(v, _)| v == id) {
                    return Err(INVALID.into());
                }
                options.push((id, name));
            }
            if !options.iter().any(|&(v, _)| f64::from(v) == default) {
                return Err(INVALID.into());
            }
            Kind::Choice(options.leak())
        }
        _ => return Err(INVALID.into()),
    };
    Ok(Field {
        key,
        group,
        label,
        default,
        kind,
        rules,
    })
}

// Alternatives separated by ';', each a conjunction of comma-separated terms.
// Only references to known controls, negation and integer equality are allowed.
fn term(text: &str) -> Option<(&str, Option<i32>, bool)> {
    let (name, neg) = text.strip_prefix('!').map_or((text, false), |s| (s, true));
    match name.split_once('=') {
        Some((key, v)) => Some((key, Some(v.parse().ok()?), neg)),
        None => Some((name, None, neg)),
    }
}
pub fn enabled(expr: &str, read: impl Fn(&str) -> Option<f64>) -> bool {
    expr.is_empty()
        || expr.split(';').any(|and| {
            and.split(',').all(|t| {
                let Some((key, eq, neg)) = term(t) else {
                    return false;
                };
                read(key).is_some_and(|v| {
                    v.is_finite() && (eq.map_or(v != 0., |n| v == n as f64) != neg)
                })
            })
        })
}

fn parse(page: usize, text: &'static str) -> Result<Vec<Field>, String> {
    let mut lines = text.trim_start_matches('\u{feff}').lines();
    let mut reference = LEGACY[page].lines();
    if lines.next() != reference.next() {
        return Err(INVALID.into());
    }
    let mut expected = reference.collect::<Vec<_>>();
    let mut fields = Vec::new();
    for line in lines {
        let mut f = field(line)?;
        f.rules.page = page;
        // Video is keyed by registry name. Audio is positional in PlaybackV5.
        let index = expected
            .iter()
            .position(|row| row.split('|').next() == Some(f.key))
            .ok_or(INVALID)?;
        if page == 1 && index != 0 {
            return Err(INVALID.into());
        }
        let base = expected.remove(index);
        f.rules.slot = LEGACY[page]
            .lines()
            .skip(1)
            .position(|row| row == base)
            .ok_or(INVALID)?;
        if base.split('|').nth(4) != line.split('|').nth(4) {
            return Err(INVALID.into());
        }
        if page == 1 {
            // Accept new labels, steps and narrower ranges without allowing
            // indices outside the codec's route tables or speaker array.
            let spec = base.split('|').nth(5).ok_or(INVALID)?;
            let safe = match f.kind {
                Kind::Choice(items) => items.iter().all(|(id, _)| {
                    spec.split(';').any(|item| {
                        item.split_once('=')
                            .and_then(|(n, _)| n.parse::<i32>().ok())
                            == Some(*id)
                    })
                }),
                Kind::Number(lo, hi, unit) => {
                    let mut bounds = spec.split(',');
                    lo >= number(bounds.next().ok_or(INVALID)?)?
                        && hi <= number(bounds.next().ok_or(INVALID)?)?
                        && unit == number(bounds.next().ok_or(INVALID)?)?
                }
                Kind::Toggle => true,
            };
            if !safe || f.rules.depth {
                return Err(INVALID.into());
            }
        }
        fields.push(f);
    }
    // Pre-toggle AR resources still use all original PlaybackV5 fields.
    if !expected.is_empty()
        && !(page == 1 && expected.len() == 1 && expected[0].starts_with("SpeakerCalibration|"))
    {
        return Err(INVALID.into());
    }
    for f in &fields {
        if f.rules.requires.is_empty() {
            continue;
        }
        for t in f.rules.requires.split([',', ';']) {
            let (name, _, _) = term(t).ok_or(INVALID)?;
            if page == 0 && name == "UseD3D11" {
                continue;
            }
            if !fields
                .iter()
                .any(|p| p.key == name && p.key != f.key && (!p.rules.depth || f.rules.depth))
            {
                return Err(INVALID.into());
            }
        }
    }
    Ok(fields)
}

#[cfg(test)]
pub fn verify(page: usize, bytes: Vec<u8>) {
    let s = String::from_utf8(bytes).unwrap().leak();
    assert_eq!(s, LEGACY[page]);
    assert_eq!(parse(page, s).unwrap().len(), [25, 85][page]);
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn dependencies_and_step() {
        let vr = bundled(0, true);
        let ar = bundled(1, false);
        let find = |k: &str| vr.iter().chain(&ar).find(|f| f.key == k).unwrap().rules;
        assert_eq!(find("DriverCount").step, 1.);
        assert_eq!(find("CinemaStrength").step, 5.);
        assert_eq!(find("LeftDistance").step, 0.1);
        assert!(!enabled(find("CinemaStrength").requires, |_| Some(0.)));
        assert!(enabled(find("CinemaStrength").requires, |_| Some(1.)));
        for mode in 0..=3 {
            for (sr, mfg, flow) in [(0, 1, 0), (1, 0, 0), (0, 1, 1), (1, 1, 1), (0, 0, 0)] {
                let read = |k: &str| {
                    Some(match k {
                        "UseD3D11" => 1,
                        "MfgMultiplier" => mfg,
                        "OpticalFlowOnly" => flow,
                        "DlssSRSourceLimit" => sr,
                        "ResearchDepthMode" => mode,
                        _ => 0,
                    } as f64)
                };
                assert_eq!(
                    enabled(find("ShowDepthOverlay").requires, read),
                    sr == 1 && matches!(mode, 0 | 1)
                        || mfg == 1 && flow == 0 && matches!(mode, 0 | 2)
                );
                assert_eq!(
                    enabled(find("MfgPreset").requires, read),
                    mfg == 1 && flow == 0
                );
            }
        }
    }
    #[test]
    fn invalid_or_mismatched_schema_rejected() {
        assert!(parse(0, LEGACY[1]).is_err());
        assert!(parse(1, LEGACY[1].replace("1,64,1,1", "1,65,1,1").leak()).is_err());
        assert!(parse(1, LEGACY[1].replace("3=Binaural", "4=Binaural").leak()).is_err());
        assert!(parse(1, LEGACY[1].replace("Driver63|", "Driver62|").leak()).is_err());
        assert!(parse(0, LEGACY[0].replace("!OpticalFlowOnly", "!BadKey").leak()).is_err());
        assert!(parse(0, LEGACY[0].replace("0,100,1,5", "0,100,1,0").leak()).is_err());
    }
    #[test]
    fn renderer_can_change_choices_and_defaults() {
        let audio = LEGACY[1].replace("0,100,1,5", "0,100,1,2");
        assert_eq!(parse(1, audio.leak()).unwrap()[3].rules.step, 2.);
        let text = LEGACY[0]
            .replace("67=C · Performance", "67=C · Performance;68=Extra")
            .replace("Adaptive Tone (%)|100|", "Adaptive Tone (%)|60|");
        let list = parse(0, text.leak()).unwrap();
        assert_eq!(list[1].default, 60.);
        assert!(matches!(list[7].kind,Kind::Choice(opts) if opts.last()==Some(&(68,"Extra"))));
    }
}
