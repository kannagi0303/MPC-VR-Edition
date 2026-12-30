// CC presets use renderer-designated fields, separate from native preset storage.
use crate::{
    config::{Field, Kind},
    panel::Panel,
};
use ::gpui::{
    Div, Entity, MouseButton,
    component::input::{Input, InputState},
    prelude::*,
};
use std::{collections::BTreeMap, fs, io::ErrorKind, path::PathBuf};

type Values = BTreeMap<String, f64>;
type Entries = Vec<(String, Values)>;
// MPC-CC-1 originally omitted these keys. Missing values inherit the editor
// state at selection, without rewriting other presets on rename or delete.
const VIDEO_ADDITIONS: [&str; 3] = ["VPSuperResolution", "VPScaling", "ResearchDepthMode"];
// AR exposes unmapped legacy routes as -1. This is a request to keep the
// existing native mode, not a route that can be restored on another system.
const AUDIO_ROUTES: [&str; 2] = ["StereoRoom", "RearRelative"];
fn preset_count(fields: &[Field]) -> usize {
    fields.iter().filter(|f| f.rules.preset).count()
}
fn valid_name(s: &str) -> bool {
    !s.is_empty() && s.trim() == s && s.chars().count() <= 16 && !s.chars().any(char::is_control)
}
fn valid(f: &Field, v: f64) -> bool {
    v.fract() == 0.
        && match f.kind {
            Kind::Toggle => v == 0. || v == 1.,
            Kind::Choice(items) => items.iter().any(|&(k, _)| k as f64 == v),
            Kind::Number(lo, hi, _) => v >= lo && v <= hi,
        }
}
fn valid_capture(fields: &[Field], current: &Values) -> bool {
    current.len() == preset_count(fields)
        && fields.iter().filter(|f| f.rules.preset).all(|f| {
            current.get(f.key).is_some_and(|&v| {
                valid(f, v) || (f.rules.page == 1 && AUDIO_ROUTES.contains(&f.key) && v == -1.)
            })
        })
}
fn store_values(page: usize, current: &Values, previous: Option<(&Values, &Values)>) -> Values {
    // Keep unknown-to-this-installation optional video fields on overwrite.
    let mut stored = previous.map_or_else(Values::new, |(old, _)| old.clone());
    stored.extend(current.clone());
    if page == 1 {
        for key in AUDIO_ROUTES {
            // An effects-only edit should not freeze a route inherited at selection.
            if current.get(key) == Some(&-1.)
                || previous.is_some_and(|(old, baseline)| {
                    !old.contains_key(key) && current.get(key) == baseline.get(key)
                })
            {
                stored.remove(key);
            }
        }
    }
    stored
}
fn path(page: usize) -> Result<PathBuf, String> {
    let dir = std::env::var_os("LOCALAPPDATA").ok_or("No local application folder.")?;
    Ok(PathBuf::from(dir)
        .join("MPC Edition")
        .join("Control Center")
        .join(["video.presets", "audio.presets"][page]))
}
fn load(page: usize, fields: &[Field]) -> Result<Entries, String> {
    let path = path(page)?;
    let text = match fs::read_to_string(path) {
        Ok(s) => s,
        Err(e) if e.kind() == ErrorKind::NotFound => return Ok(vec![]),
        Err(e) => return Err(e.to_string()),
    };
    parse(&text, page, fields)
}
fn parse(text: &str, page: usize, fields: &[Field]) -> Result<Entries, String> {
    let mut lines = text.lines();
    let bad = "Unrecognized preset file. Presets are read-only.";
    if fields.is_empty()
        || fields.iter().any(|f| f.rules.page != page)
        || lines.next() != Some("MPC-CC-1")
    {
        return Err(bad.into());
    }
    let mut out: Entries = vec![];
    let catalog = (page == 0).then(|| crate::schema::bundled(0, true));
    for line in lines {
        let mut cols = line.split('\t');
        let name = cols.next().ok_or(bad)?;
        if !valid_name(name)
            || out
                .iter()
                .any(|(n, _)| n.to_lowercase() == name.to_lowercase())
        {
            return Err(bad.into());
        }
        let mut values = Values::new();
        for col in cols {
            let (key, number) = col.split_once('=').ok_or(bad)?;
            let v = number.parse::<f64>().map_err(|_| bad)?;
            // Keep inactive keys for installations without the depth bundle
            // or with an older renderer. Only active fields can be staged.
            let field = fields
                .iter()
                .find(|f| f.key == key && f.rules.preset)
                .or_else(|| {
                    catalog
                        .as_ref()?
                        .iter()
                        .find(|f| VIDEO_ADDITIONS.contains(&key) && f.key == key)
                });
            if !field.is_some_and(|f| valid(f, v)) || values.insert(key.into(), v).is_some() {
                return Err(bad.into());
            }
        }
        if fields.iter().any(|f| {
            f.rules.preset
                && !values.contains_key(f.key)
                && !(page == 0 && VIDEO_ADDITIONS.contains(&f.key))
                && !(page == 1 && AUDIO_ROUTES.contains(&f.key))
        }) || (page == 0
            && values.contains_key("VPScaling") != values.contains_key("VPSuperResolution"))
        {
            return Err(bad.into());
        }
        out.push((name.into(), values));
    }
    Ok(out)
}
fn serialize(entries: &[(String, Values)]) -> String {
    let mut data = "MPC-CC-1\n".to_owned();
    for (name, values) in entries {
        data.push_str(name);
        for (key, v) in values {
            data.push_str(&format!("\t{key}={v}"))
        }
        data.push('\n');
    }
    data
}
fn persist(page: usize, entries: &[(String, Values)]) -> Result<(), String> {
    let path = path(page)?;
    let data = serialize(entries);
    let temp = path.with_extension("presets.tmp");
    fs::create_dir_all(path.parent().unwrap())
        .and_then(|_| fs::write(&temp, data))
        .and_then(|_| fs::rename(&temp, &path))
        .map_err(|e| e.to_string())
}
#[derive(Clone, Copy, PartialEq)]
enum Action {
    Add,
    Rename,
    Overwrite,
    Delete,
}
struct Edit {
    index: Option<usize>,
    name: Entity<InputState>,
}
// Slot zero is the immutable opening snapshot, never part of the on-disk list.
// Do not rematch from render(): a manual edit must keep the Save target stable.
fn first_match(entries: &Entries, values: &Values) -> usize {
    if values.is_empty() {
        return 0;
    }
    entries
        .iter()
        .enumerate()
        .skip(1)
        .find(|(_, (_, v))| {
            values.iter().all(|(key, value)| match v.get(key) {
                Some(saved) => saved == value,
                None => {
                    VIDEO_ADDITIONS.contains(&key.as_str()) || AUDIO_ROUTES.contains(&key.as_str())
                }
            })
        })
        .map_or(0, |(i, _)| i)
}
fn stage_values(mut current: Values, saved: &Values) -> Values {
    for (key, value) in &mut current {
        if let Some(stored) = saved.get(key) {
            *value = *stored;
        }
    }
    current
}
struct Bank {
    entries: Entries,
    selected: usize,
    baseline: Values,
    edit: Option<Edit>,
    deleting: bool,
    error: Option<String>,
    feedback: Option<String>,
}
pub struct Presets([Bank; 2]);
impl Presets {
    pub fn external_save(&mut self, page: usize, c: &crate::settings::Controls, rematch: bool) {
        if rematch {
            self.0[page].selected = 0;
        }
        self.update_current(page, c);
    }
    pub fn update_current(&mut self, page: usize, c: &crate::settings::Controls) {
        let bank = &mut self.0[page];
        for (field, &value) in c.fields.iter().zip(&c.before) {
            if let Some(old) = bank.entries[0].1.get_mut(field.key) {
                *old = value;
            }
        }
        // Keep a named preset selected so its edits can still be saved separately.
        if bank.selected == 0 {
            bank.selected = first_match(&bank.entries, &bank.entries[0].1);
            bank.baseline = bank.entries[0].1.clone();
        }
    }
    pub fn new(controls: &[crate::settings::Controls; 2]) -> Self {
        Self(std::array::from_fn(|page| {
            Self::bank(page, &controls[page])
        }))
    }
    pub fn reload(&mut self, page: usize, c: &crate::settings::Controls) {
        self.0[page] = Self::bank(page, c);
    }
    fn bank(page: usize, c: &crate::settings::Controls) -> Bank {
        let current: Values = c
            .fields
            .iter()
            .zip(&c.before)
            .filter(|(f, _)| f.rules.preset)
            .map(|(f, &v)| (f.key.to_owned(), v))
            .collect();
        let mut entries = vec![("Current".into(), current)];
        let error = c
            .error
            .clone()
            .or_else(|| load(page, &c.fields).map(|v| entries.extend(v)).err());
        Bank {
            selected: first_match(&entries, &entries[0].1),
            baseline: entries[0].1.clone(),
            entries,
            edit: None,
            deleting: false,
            error,
            feedback: None,
        }
    }
}
pub(crate) fn chip(label: String, accent: u32, selected: bool) -> Div {
    div()
        .flex_none()
        .h(px(25.))
        .flex()
        .items_center()
        .px_2()
        .rounded(px(6.))
        .justify_center()
        .cursor_pointer()
        .text_xs()
        .border_1()
        .bg(if selected {
            rgba(accent << 8 | 50)
        } else {
            rgba(0x101d2bdb)
        })
        .border_color(if selected {
            rgb(accent)
        } else {
            rgba(0xffffff36)
        })
        .text_color(if selected { rgb(accent) } else { rgb(0xe4ebf5) })
        .hover(|s| s.bg(rgba(accent << 8 | 65)))
        .child(label)
}
impl Panel {
    pub fn editing_preset(&self) -> bool {
        if self.controls[self.page].error.is_some() {
            return false;
        }
        let bank = &self.presets.0[self.page];
        bank.edit.is_some() || bank.deleting
    }
    pub fn restore_defaults(&mut self, w: &mut Window, cx: &mut Context<Self>) {
        let controls = &mut self.controls[self.page];
        if controls.error.is_some() {
            return;
        }
        controls.stage_defaults(w, cx);
        let values = self.capture_preset(cx);
        let bank = &mut self.presets.0[self.page];
        bank.selected = first_match(&bank.entries, &values);
        bank.baseline = if bank.selected == 0 {
            bank.entries[0].1.clone()
        } else {
            values
        };
        bank.feedback = None;
        self.message.clear();
        cx.notify();
    }
    fn capture_preset(&self, cx: &App) -> Values {
        let controls = &self.controls[self.page];
        if controls.before.is_empty() {
            return Values::new();
        }
        controls
            .fields
            .iter()
            .enumerate()
            .filter(|(_, f)| f.rules.preset)
            .map(|(i, f)| (f.key.to_owned(), controls.value(i, cx)))
            .collect()
    }
    fn edit_preset(&mut self, index: Option<usize>, w: &mut Window, cx: &mut Context<Self>) {
        let bank = &mut self.presets.0[self.page];
        let text = index.map(|i| bank.entries[i].0.clone()).unwrap_or_default();
        bank.edit = Some(Edit {
            index,
            name: cx.new(|cx| InputState::new(w, cx).default_value(text)),
        });
        bank.deleting = false;
        bank.feedback = None;
        cx.notify()
    }
    fn save_preset(&mut self, action: Action, cx: &App) -> Result<(), String> {
        let page = self.page;
        crate::registration::check_access(page)?;
        let current = self.capture_preset(cx);
        let bank = &mut self.presets.0[page];
        if matches!(action, Action::Delete) && !bank.deleting {
            bank.deleting = true;
            bank.feedback = None;
            return Ok(());
        }
        if matches!(action, Action::Add | Action::Overwrite)
            && !valid_capture(&self.controls[page].fields, &current)
        {
            return Err("Choose supported settings before saving a preset.".into());
        }
        let mut entries = bank.entries.clone();
        let mut selected = bank.selected;
        match action {
            Action::Add | Action::Rename => {
                let edit = bank.edit.as_ref().ok_or("Specify a preset name.")?;
                let name = edit.name.read(cx).value().trim().to_owned();
                if !valid_name(&name)
                    || entries.iter().enumerate().any(|(i, (n, _))| {
                        Some(i) != edit.index && n.to_lowercase() == name.to_lowercase()
                    })
                {
                    return Err("Enter a unique name (1–16 characters).".into());
                }
                if let Some(i) = edit.index.filter(|&i| i != 0) {
                    entries[i].0 = name;
                } else {
                    selected = entries.len();
                    entries.push((name, store_values(page, &current, None)));
                }
            }
            _ if selected == 0 => return Err("Current is read-only.".into()),
            Action::Overwrite => {
                entries[selected].1 =
                    store_values(page, &current, Some((&entries[selected].1, &bank.baseline)));
            }
            Action::Delete => {
                entries.remove(selected);
                selected = first_match(&entries, &current);
            }
        }
        if load(page, &self.controls[page].fields)? != bank.entries[1..] {
            return Err("Presets changed. Reopen Control Center.".into());
        }
        persist(page, &entries[1..])?;
        bank.entries = entries;
        bank.selected = selected;
        if !matches!(action, Action::Rename) {
            bank.baseline = if selected == 0 {
                bank.entries[0].1.clone()
            } else {
                current
            };
        }
        bank.deleting = false;
        bank.feedback = None;
        bank.edit = None;
        Ok(())
    }
    pub fn preset_bar(&self, cx: &Context<Self>) -> Div {
        let page = self.page;
        let bank = &self.presets.0[page];
        let accent = self.accent();
        let mut row = div().flex().flex_wrap().gap_1();
        if self.controls[page].error.is_some() {
            return row;
        }
        let current = self.capture_preset(cx);
        let allow =
            self.controls[page].error.is_none() && bank.error.is_none() && self.publisher.is_ok();
        let changed = bank.baseline != current;
        for (i, (name, _)) in bank.entries.iter().enumerate() {
            let selected = bank.selected == i;
            // A previous CC version allowed users to save a preset named Current.
            let mut label = if i != 0 && name.eq_ignore_ascii_case("Current") {
                format!("{name} (preset)")
            } else {
                name.clone()
            };
            if selected && changed {
                label.push_str(" •")
            }
            if self.editing_preset() {
                row = row.child(chip(label, accent, selected).opacity(0.5));
                continue;
            }
            let item = chip(label, accent, selected)
                .id(("preset", page * 10000 + i))
                .on_click(cx.listener(move |s, _, w, cx| {
                    let bank = &mut s.presets.0[page];
                    bank.selected = i;
                    bank.edit = None;
                    bank.deleting = false;
                    bank.feedback = None;
                    let staged =
                        stage_values(s.capture_preset(cx), &s.presets.0[page].entries[i].1);
                    s.controls[page].stage(&staged, w, cx);
                    s.presets.0[page].baseline = staged;
                    s.message.clear();
                    cx.notify();
                }));
            row = row.child(item.when(allow && i != 0, |el| {
                el.on_mouse_down(
                    MouseButton::Right,
                    cx.listener(move |s, _, w, cx| s.edit_preset(Some(i), w, cx)),
                )
            }));
        }
        if allow && !self.editing_preset() {
            row = row.child(
                chip("＋".into(), accent, false)
                    .id("preset-new")
                    .on_click(cx.listener(|s, _, w, cx| s.edit_preset(None, w, cx))),
            );
        }
        let mut bar = div().flex().flex_col().gap_1().flex_none();
        if let Some(err) = &bank.error {
            return bar.child(row).child(div().text_xs().child(err.clone()));
        }
        if !allow || (bank.selected == 0 && !self.editing_preset()) {
            return bar.child(row);
        }
        let mut line = div().flex().justify_end().items_center().gap_1();
        let action_button = |action: Action, title: &'static str, color: u32| {
            chip(title.into(), color, true)
                .id(title)
                .on_click(cx.listener(move |s, _, _, cx| {
                    if let Err(e) = s.save_preset(action, cx) {
                        s.presets.0[page].feedback = Some(e)
                    }
                    cx.notify();
                }))
        };
        if let Some(edit) = &bank.edit {
            let (action, title) = if edit.index.is_some() {
                (Action::Rename, "Rename")
            } else {
                (Action::Add, "Add")
            };
            line = line
                .child(
                    div()
                        .flex_1()
                        .min_w_0()
                        .bg(rgba(0x081523de))
                        .rounded(px(6.))
                        .border_1()
                        .border_color(rgb(accent))
                        .child(Input::new(&edit.name).appearance(false)),
                )
                .child(action_button(action, title, accent));
        } else if bank.deleting {
            line = line.child(action_button(Action::Delete, "Confirm delete", 0xff9999));
        } else {
            if changed {
                line = line.child(action_button(Action::Overwrite, "Save", accent))
            }
            line = line.child(action_button(Action::Delete, "Delete", 0xff9999));
        }
        if bank.edit.is_some() || bank.deleting {
            line = line.child(chip("×".into(), accent, false).id("preset-close").on_click(
                cx.listener(move |s, _, _, cx| {
                    let bank = &mut s.presets.0[page];
                    bank.edit = None;
                    bank.deleting = false;
                    bank.feedback = None;
                    cx.notify()
                }),
            ));
        }
        if bank.edit.is_some() {
            bar = bar.child(row).child(line);
        } else {
            // Keep actions together on the right while the preset chips wrap independently.
            bar = bar.child(
                div()
                    .flex()
                    .items_start()
                    .gap_1()
                    .child(row.flex_1().min_w_0())
                    .child(line.flex_none()),
            );
        }
        if let Some(err) = &bank.feedback {
            bar = bar.child(div().text_xs().child(err.clone()))
        }
        bar
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    fn defaults(_page: usize, fields: &[Field]) -> Values {
        fields
            .iter()
            .filter(|f| f.rules.preset)
            .map(|f| (f.key.to_owned(), f.default))
            .collect()
    }
    #[test]
    fn renderer_defaults_preserve_custom_default_preset() {
        let native = defaults(1, &crate::audio::fields());
        let mut custom = native.clone();
        custom.insert("CinemaStrength".into(), 20.);
        let entries = vec![
            ("Current".into(), custom.clone()),
            ("Default".into(), custom.clone()),
            ("Studio".into(), native.clone()),
        ];
        assert_eq!(first_match(&entries, &native), 2);
        assert_eq!(entries[1].1, custom);
    }

    #[test]
    fn first_match_skips_current_and_rechecks_after_removal() {
        let values = Values::from([("CinemaStrength".into(), 17.)]);
        let mut entries = vec![
            ("Current".into(), values.clone()),
            ("A".into(), Values::new()),
            ("B".into(), values.clone()),
            ("C".into(), values.clone()),
        ];
        assert_eq!(first_match(&entries, &values), 2);
        entries.remove(2);
        assert_eq!(first_match(&entries, &values), 2);
        entries.remove(2);
        assert_eq!(first_match(&entries, &values), 0);
    }
    #[test]
    fn edition_only_round_trip() {
        for (page, fields, key) in [
            (
                0,
                crate::video::control_fields(true),
                "AdaptiveToneStrength",
            ),
            (1, crate::audio::fields(), "CinemaStrength"),
        ] {
            let mut v = defaults(page, &fields);
            assert_eq!(v.len(), preset_count(&fields));
            assert_eq!(v.len(), if page == 0 { 18 } else { 12 });
            for protected in [
                "ShowStatistics",
                "ShowEditionDetails",
                "ShowMfgMotion",
                "ShowFeatureBadges",
                "PlaybackBadgeCorner",
                "ShowStartupLogo",
                "ShowDepthOverlay",
                "Spacing",
                "DriverCount",
                "Driver0",
                "LeftDistance",
            ] {
                assert!(!v.contains_key(protected))
            }
            v.insert(key.to_owned(), 37.);
            let data = vec![("演唱會".to_owned(), v)];
            let encoded = serialize(&data);
            assert_eq!(parse(&encoded, page, &fields).unwrap(), data);
            assert!(parse(&encoded, 1 - page, &fields).is_err());
            assert!(parse(&encoded.replace("演唱會", "DEFAULT"), page, &fields).is_ok());
            assert!(parse(&encoded.replace("=37", "=101"), page, &fields).is_err());
            assert!(
                parse(
                    &encoded.replace("演唱會", "演唱會\tShowStatistics=1"),
                    page,
                    &fields
                )
                .is_err()
            );
        }
    }

    #[test]
    fn audio_legacy_routes_are_inherited_without_changing_native_modes() {
        use crate::{audio, config::Raw};
        let fields = audio::fields();
        for raw in [
            Raw::new(),
            Raw::from([
                ("StereoRoom".into(), (4, 6u32.to_le_bytes().to_vec())),
                ("RearRelative".into(), (4, 4u32.to_le_bytes().to_vec())),
            ]),
        ] {
            let before = audio::decode(&raw, &fields).unwrap();
            let mut current: Values = fields
                .iter()
                .zip(&before)
                .filter(|(f, _)| f.rules.preset)
                .map(|(f, &v)| (f.key.to_owned(), v))
                .collect();
            current.insert("CinemaStrength".into(), 35.);
            assert!(valid_capture(&fields, &current));
            let saved = store_values(1, &current, None);
            for key in AUDIO_ROUTES {
                assert_eq!(saved.contains_key(key), current[key] != -1.);
            }
            let encoded = serialize(&[("Concert".into(), saved.clone())]);
            assert!(!encoded.contains("=-1"));
            let parsed = parse(&encoded, 1, &fields).unwrap();
            assert_eq!(parsed[0].1, saved);
            let staged = stage_values(current.clone(), &parsed[0].1);
            assert_eq!(staged, current);
            let after = fields
                .iter()
                .zip(&before)
                .map(|(f, &v)| staged.get(f.key).copied().unwrap_or(v))
                .collect::<Vec<_>>();
            let patch = audio::encode(&raw, &fields, &before, &after).unwrap();
            assert!(patch.contains_key("PlaybackV5"));
            assert!(AUDIO_ROUTES.iter().all(|&k| !patch.contains_key(k)));
        }
    }

    #[test]
    fn inherited_audio_preset_only_captures_explicit_route_changes() {
        let fields = crate::audio::fields();
        let current = defaults(1, &fields);
        let mut saved = current.clone();
        for key in AUDIO_ROUTES {
            saved.remove(key);
        }
        let entries = vec![
            ("Current".into(), current.clone()),
            ("Concert".into(), saved.clone()),
        ];
        assert_eq!(first_match(&entries, &current), 1);
        let baseline = stage_values(current.clone(), &saved);
        assert_eq!(baseline, current);
        let mut edited = baseline.clone();
        edited.insert("CinemaStrength".into(), 35.);
        assert_ne!(edited, baseline);
        let effects = store_values(1, &edited, Some((&saved, &baseline)));
        assert!(AUDIO_ROUTES.iter().all(|&k| !effects.contains_key(k)));
        edited.insert("RearRelative".into(), 0.);
        let changed = store_values(1, &edited, Some((&saved, &baseline)));
        assert_eq!(changed["RearRelative"], 0.);
        assert!(!changed.contains_key("StereoRoom"));
        assert_eq!(stage_values(current.clone(), &changed), edited);
        edited.insert("RearRelative".into(), -1.);
        assert!(
            !store_values(1, &edited, Some((&changed, &baseline))).contains_key("RearRelative")
        );
        edited.insert("RearRelative".into(), -2.);
        assert!(!valid_capture(&fields, &edited));
        let mut invalid = saved;
        invalid.remove("CinemaStrength");
        assert!(parse(&serialize(&[("Bad".into(), invalid)]), 1, &fields).is_err());
    }

    #[test]
    fn applying_default_includes_vp_but_preserves_statistics_and_osd() {
        let fields = crate::video::control_fields(false);
        let raw = crate::config::Raw::from_iter(
            [
                ("VPScaling", 0u32),
                ("VPSuperResolution", 3),
                ("ShowStatistics", 1),
                ("ShowStartupLogo", 0),
                ("ShowEditionDetails", 1),
                ("AdaptiveToneStrength", 37),
            ]
            .into_iter()
            .map(|(k, v)| (k.to_owned(), (4, v.to_le_bytes().to_vec()))),
        );
        let before = crate::video::decode(&raw, &fields).unwrap();
        let preset = defaults(0, &fields);
        let after = fields
            .iter()
            .zip(&before)
            .map(|(f, &old)| preset.get(f.key).copied().unwrap_or(old))
            .collect::<Vec<_>>();
        let patch = crate::video::encode(&raw, &fields, &before, &after).unwrap();
        assert_eq!(patch.len(), 3);
        assert_eq!(patch["VPScaling"].1, 1u32.to_le_bytes());
        assert_eq!(patch["VPSuperResolution"].1, 0u32.to_le_bytes());
        assert_eq!(patch["AdaptiveToneStrength"].1, 100u32.to_le_bytes());
    }

    #[test]
    fn legacy_presets_inherit_then_track_new_video_settings() {
        let fields = crate::video::control_fields(true);
        let mut current = defaults(0, &fields);
        let mut old = current.clone();
        for key in VIDEO_ADDITIONS {
            old.remove(key).unwrap();
        }
        let original = serialize(&[("Old".into(), old.clone())]);
        let mut saved = parse(&original, 0, &fields).unwrap();
        current.insert("VPSuperResolution".into(), 3.);
        current.insert("VPScaling".into(), 0.);
        current.insert("ResearchDepthMode".into(), 3.);
        let baseline = stage_values(current.clone(), &saved[0].1);
        assert_eq!(baseline, current);
        assert_eq!(
            first_match(
                &vec![("Current".into(), current.clone()), saved[0].clone()],
                &current
            ),
            1
        );
        assert_eq!(serialize(&saved), original);
        for key in VIDEO_ADDITIONS {
            let mut edited = baseline.clone();
            edited.insert(key.into(), 1.);
            assert_ne!(baseline, edited);
            saved[0].1.extend(edited.clone());
            assert_eq!(parse(&serialize(&saved), 0, &fields).unwrap()[0].1, edited);
        }
        old.remove("MfgMultiplier");
        assert!(parse(&serialize(&[("Bad".into(), old)]), 0, &fields).is_err());
    }

    #[test]
    fn missing_depth_bundle_preserves_saved_mode() {
        let full = crate::video::control_fields(true);
        let lite = crate::video::control_fields(false);
        let mut values = defaults(0, &full);
        values.insert("ResearchDepthMode".into(), 3.);
        let mut saved = parse(&serialize(&[("Film".into(), values)]), 0, &lite).unwrap();
        let mut edited = stage_values(defaults(0, &lite), &saved[0].1);
        assert!(!edited.contains_key("ResearchDepthMode"));
        edited.insert("VPScaling".into(), 0.);
        saved[0].1.extend(edited);
        let restored = parse(&serialize(&saved), 0, &full).unwrap();
        assert_eq!(restored[0].1["ResearchDepthMode"], 3.);
        assert_eq!(restored[0].1["VPScaling"], 0.);
        let lite_only = serialize(&[("Lite".into(), defaults(0, &lite))]);
        assert!(parse(&lite_only, 0, &full).is_ok());
    }
}
