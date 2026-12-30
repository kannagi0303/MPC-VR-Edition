use crate::audio_sync::{self, driver};
use crate::number::Number;
use crate::speaker_limits::{self, Hints};
use crate::{
    config::{self, Field, Kind, Raw},
    panel::Panel,
    registration::{RENDERERS, State, check_access},
    video,
};
use ::gpui::{
    Div, FontWeight,
    component::{
        button::{Button, ButtonVariants},
        menu::{DropdownMenu, PopupMenuItem},
    },
    prelude::*,
};
enum Editor {
    Pick(f64),
    Numeric(Number),
}
pub struct Controls {
    pub fields: Vec<Field>,
    linked: bool,
    pub last_measurement: Option<usize>,
    inches: bool,
    conflicts: Vec<usize>,
    raw: Raw,
    pub before: Vec<f64>,
    editors: Vec<Editor>,
    pub error: Option<String>,
    pub package_warning: Option<String>,
}

// Missing optional files must never disable the base renderer, the other
// page, or overwrite stored preferences with fallback values.
fn video_assets(exists: impl Fn(&str) -> bool) -> (bool, Option<String>) {
    let mut missing = Vec::new();
    if !exists("edition/mfg/mpcvrmfg_nvngx.dll") || !exists("edition/mfg/nvngx_dlssg.dll") {
        missing.push("DLSS MFG");
    }
    if !exists("edition/sr/nvngx_dlss.dll") {
        missing.push("DLSS SR / DLAA");
    }
    let dml = exists("edition/DirectML.dll");
    if !dml || !exists("edition/svdlut-fivek-srgb.dmlgraph") {
        missing.push("Color Enhancement");
    }
    let depth = exists("RESEARCH-ONLY.txt");
    let ready = depth
        && dml
        && exists("edition/dp2-s-w4-352x192-fp16.dmlgraph")
        && exists("edition/depthpro2-s-fp16.dmlweights");
    if depth && !ready {
        missing.push("Depth Estimation");
    }
    (
        ready,
        (!missing.is_empty()).then(|| {
            format!(
                "Missing files for {}. Restore the edition folder.",
                missing.join(", ")
            )
        }),
    )
}

impl Controls {
    pub fn load(
        page: usize,
        state: State,
        inches: bool,
        w: &mut Window,
        cx: &mut Context<Panel>,
    ) -> Self {
        let mut package_warning = None;
        let mut fields = vec![];
        let mut raw = Raw::new();
        let result = (|| {
            state.access(RENDERERS[page].file)?;
            crate::compat::check(page)?;
            let depth = if page == 0 {
                let exe = std::env::current_exe().map_err(|e| e.to_string())?;
                let (ready, warning) = video_assets(|path| exe.with_file_name(path).is_file());
                package_warning = warning;
                ready
            } else {
                false
            };
            fields = crate::schema::load(page, depth)?;
            let (stored, values) = config::snapshot(page, &fields)?;
            raw = stored;
            Ok::<_, String>(values)
        })();
        let (before, error) = match result {
            Ok(v) => (v, None),
            Err(e) => (Vec::new(), Some(e)),
        };
        let mut s = Self {
            linked: false,
            last_measurement: None,
            inches: page == 1 && inches,
            conflicts: Vec::new(),
            fields,
            raw,
            before: vec![],
            editors: vec![],
            error,
            package_warning,
        };
        s.populate(&before, w, cx);
        s.before = before;
        s
    }
    pub fn refresh_settings(
        &mut self,
        page: usize,
        stamp: u64,
        w: &mut Window,
        cx: &mut Context<Panel>,
    ) -> Result<Option<bool>, String> {
        let (raw, values) = config::snapshot(page, &self.fields)?;
        if config::write_stamp(page) != Some(stamp) {
            return Err("Settings changed while reading. Retrying…".into());
        }
        if raw == self.raw {
            return Ok(None);
        }
        if page == 1 {
            let mut local: Vec<_> = (0..values.len()).map(|i| self.value(i, cx)).collect();
            let linked = self.linked;
            let old_symmetric = audio_sync::symmetric(&self.fields, &self.before);
            audio_sync::merge(
                &self.fields,
                &self.before,
                &mut local,
                &values,
                &mut self.conflicts,
            );
            let rematch = self
                .fields
                .iter()
                .enumerate()
                .all(|(i, f)| !f.rules.preset || local[i] == values[i]);
            self.linked = (linked || !old_symmetric) && audio_sync::symmetric(&self.fields, &local);
            for (i, &value) in local.iter().enumerate() {
                if value.is_finite() && self.raw_editor(i, cx) != value {
                    self.editors[i] = Self::make_editor(&self.fields[i], value, self.inches, w, cx);
                }
            }
            self.raw = raw;
            self.before = values;
            return Ok(Some(rematch));
        }
        // Rebase on the external save. Local edits stay editable and Cancel
        // now returns to the player's new values, including a changed switch.
        let mut rematch = true;
        for (i, &new) in values.iter().enumerate() {
            let local = self.value(i, cx);
            if local == self.before[i] && new != local {
                self.editors[i] = Self::make_editor(&self.fields[i], new, self.inches, w, cx);
            } else if self.fields[i].rules.preset && local != new {
                rematch = false;
            }
        }
        self.raw = raw;
        self.before = values;
        Ok(Some(rematch))
    }
    pub fn conflict(&self) -> Option<(usize, String)> {
        let &i = self.conflicts.first()?;
        let field = &self.fields[i];
        let label = if field.key == "DriverCount" {
            "Driver list".into()
        } else if let Some(n) = driver(field.key) {
            format!("Driver {}", n + 1)
        } else if field.key.ends_with("Strength") {
            self.fields[i - 1].label.to_owned()
        } else {
            field.label.to_owned()
        };
        Some((i, label))
    }
    pub fn resolve(&mut self, i: usize, take_saved: bool, w: &mut Window, cx: &mut Context<Panel>) {
        if !self.conflicts.contains(&i) {
            return;
        }
        self.conflicts.retain(|&j| j != i);
        if !take_saved {
            return;
        }
        if matches!(
            self.fields[i].key,
            "LeftDistance" | "RightDistance" | "LeftToe" | "RightToe"
        ) {
            self.linked = false;
        }
        for (j, f) in self.fields.iter().enumerate() {
            if i == j || (self.fields[i].key == "DriverCount" && driver(f.key).is_some()) {
                self.editors[j] = Self::make_editor(f, self.before[j], self.inches, w, cx);
            }
        }
    }
    pub fn stage_defaults(&mut self, w: &mut Window, cx: &mut Context<Panel>) {
        // A missing registry key can select a legacy route, unlike the native Default button.
        let defaults: Vec<_> = self.fields.iter().map(|f| f.default).collect();
        self.populate(&defaults, w, cx);
    }
    fn populate(&mut self, values: &[f64], w: &mut Window, cx: &mut Context<Panel>) {
        self.last_measurement = None;
        self.linked = audio_sync::symmetric(&self.fields, values);
        self.editors = self
            .fields
            .iter()
            .zip(values)
            .map(|(f, &v)| Self::make_editor(f, v, self.inches, w, cx))
            .collect()
    }
    fn make_editor(
        f: &Field,
        v: f64,
        inches: bool,
        w: &mut Window,
        cx: &mut Context<Panel>,
    ) -> Editor {
        match f.kind {
            Kind::Number(..) => Editor::Numeric(Number::new(f, v, inches, w, cx)),
            _ => Editor::Pick(v),
        }
    }
    pub fn stage(
        &mut self,
        values: &std::collections::BTreeMap<String, f64>,
        w: &mut Window,
        cx: &mut Context<Panel>,
    ) {
        if self.error.is_some() {
            return;
        }
        for (i, f) in self.fields.iter().enumerate() {
            let Some(&v) = values.get(f.key) else {
                continue;
            };
            if crate::statistics::is_stat(f.key) {
                continue;
            }
            self.editors[i] = Self::make_editor(f, v, self.inches, w, cx);
        }
        cx.notify()
    }
    pub fn value(&self, i: usize, cx: &App) -> f64 {
        if self.linked && matches!(self.fields[i].key, "RightDistance" | "RightToe") {
            return self.value(i - 1, cx);
        }
        self.raw_editor(i, cx)
    }
    fn raw_editor(&self, i: usize, cx: &App) -> f64 {
        match &self.editors[i] {
            Editor::Pick(v) => *v,
            Editor::Numeric(number) => number.value(cx),
        }
    }
    fn enabled(&self, key: &str, cx: &App) -> bool {
        if self.error.is_some() {
            return false;
        }
        let Some(f) = self.fields.iter().find(|f| f.key == key) else {
            return false;
        };
        crate::schema::enabled(f.rules.requires, |name| {
            if name == "UseD3D11" {
                return Some(video::read(&self.raw, name).unwrap_or(1) as f64);
            }
            self.fields
                .iter()
                .position(|f| f.key == name)
                .map(|i| self.value(i, cx))
        })
    }
    fn count(&self, cx: &App) -> usize {
        self.fields
            .iter()
            .position(|f| f.key == "DriverCount")
            .filter(|&i| i < self.editors.len())
            .map(|i| (self.value(i, cx) as usize).clamp(1, 64))
            .unwrap_or(0)
    }
    fn pending_stats(&self, cx: &App) -> bool {
        self.before
            .iter()
            .enumerate()
            .any(|(i, &v)| crate::statistics::is_stat(self.fields[i].key) && self.value(i, cx) != v)
    }
    pub fn dirty(&self, cx: &App) -> bool {
        self.before.iter().enumerate().any(|(i, &v)| {
            !driver(self.fields[i].key).is_some_and(|n| n >= self.count(cx))
                && v != self.value(i, cx)
        })
    }
    pub fn preview(&self, page: usize, cx: &App) -> Option<[u32; 10]> {
        if self.error.is_some() {
            return None;
        }
        let keys: &[&str] = if page == 0 {
            &[
                "EnhancementEnabled",
                "ColorEnhancementStrength",
                "MemoryColorStrength",
                "SkinToneStrength",
                "AdaptiveToneStrength",
            ]
        } else {
            &[
                "Separation",
                "SeparationStrength",
                "Cinema",
                "CinemaStrength",
                "VirtualBass",
                "VirtualBassStrength",
                "FullBand",
                "FullBandStrength",
                "Transient",
                "TransientStrength",
            ]
        };
        let mut values = [0; 10];
        let mut changed = false;
        for (n, k) in keys.iter().enumerate() {
            let i = self.fields.iter().position(|f| f.key == *k)?;
            let v = self.value(i, cx);
            if !v.is_finite() || v.fract() != 0. || !(0.0..=100.0).contains(&v) {
                return None;
            }
            changed |= v != self.before[i];
            values[n] = v as u32;
        }
        if page == 0 {
            if let Some(i) = self
                .fields
                .iter()
                .position(|f| f.key == "ResearchDepthMode")
            {
                let route = self.value(i, cx);
                changed |= route != self.before[i];
                // Word 5 stays zero for v1 clients without a depth model.
                values[5] = route as u32 + 1;
            }
        }
        changed.then_some(values)
    }
    fn patch(&self, page: usize, cx: &App) -> Result<(Raw, Vec<f64>), String> {
        if !self.dirty(cx) {
            return Ok((Raw::new(), self.before.clone()));
        }
        if let Some(e) = &self.error {
            return Err(e.clone());
        }
        check_access(page)?;
        let mut after = Vec::new();
        for (i, f) in self.fields.iter().enumerate() {
            if driver(f.key).is_some_and(|n| n >= self.count(cx)) {
                after.push(f.default);
                continue;
            }
            let v = self.value(i, cx);
            if let Kind::Number(lo, hi, step) = f.kind {
                if v != self.before[i]
                    && (!v.is_finite() || v < lo || v > hi || (step >= 1. && v.fract() != 0.))
                {
                    if self.inches && f.label.ends_with("(cm)") {
                        return Err(format!(
                            "{}: enter a value from {:.4} to {:.4}.",
                            f.label.replace("(cm)", "(in)"),
                            lo / crate::number::CM_PER_INCH,
                            hi / crate::number::CM_PER_INCH
                        ));
                    }
                    return Err(format!("{}: enter a value from {} to {}.", f.label, lo, hi));
                }
            }
            after.push(v);
        }
        let patch = config::patch(page, &self.raw, &self.fields, &self.before, &after)?;
        Ok((patch, after))
    }
}
fn row() -> Div {
    div()
        .flex()
        .items_center()
        .gap_1()
        .min_h(px(28.))
        .text_size(px(12.))
}
impl Panel {
    pub fn sync_preview(&mut self, cx: &App) {
        self.sync_page_preview(self.page, cx);
    }
    pub fn sync_page_preview(&mut self, i: usize, cx: &App) {
        let c = &self.controls[i];
        if c.error.is_some() {
            return;
        }
        if self
            .publisher
            .as_ref()
            .is_ok_and(|p| !p.control.previewing(i))
            && c.dirty(cx)
            && let Err(error) = check_access(i)
        {
            self.cancel_page(i);
            self.controls[i].error = Some(error);
            return;
        }
        if i == 1 {
            let count = c.count(cx);
            let values = c
                .fields
                .iter()
                .enumerate()
                .map(|(j, f)| {
                    if driver(f.key).is_some_and(|n| n >= count) {
                        c.before[j]
                    } else {
                        c.value(j, cx)
                    }
                })
                .collect();
            // Do not publish a partial triangle. The existing live heartbeat
            // keeps the most recent accepted preview active while editing.
            if !self
                .speaker_cache
                .stage(&c.raw, &c.fields, &c.before, values)
            {
                return;
            }
        }
        if let Ok(p) = &mut self.publisher {
            let accepted = (i == 1).then(|| self.speaker_cache.values()).flatten();
            if let Some(data) =
                crate::control_live::Snapshot::collect(i, &c.fields, &c.before, |j| {
                    accepted.map_or_else(|| c.value(j, cx), |v| v[j])
                })
            {
                p.control.update(i, data, false);
            }
        }
        let next = self.controls[i].preview(i, cx);
        if next == self.sent[i] {
            return;
        }
        // Ignore partial edits (e.g. clearing a number before typing).
        if next.is_none()
            && self.controls[i].fields.iter().enumerate().any(|(n, f)| {
                if !matches!(
                    f.group,
                    "Video Enhancement" | "Audio Enhancement" | "Spatial Audio"
                ) || !matches!(f.kind, Kind::Number(..))
                    || self.controls[i].error.is_some()
                {
                    return false;
                }
                let v = self.controls[i].value(n, cx);
                !v.is_finite() || v.fract() != 0. || !(0.0..=100.0).contains(&v)
            })
        {
            return;
        }
        if let Ok(p) = &mut self.publisher {
            p.send(i, u32::from(next.is_some()), next.unwrap_or_default());
            self.sent[i] = next;
        }
    }
    pub fn cancel_live(&mut self) {
        for i in 0..2 {
            self.cancel_page(i);
        }
    }
    pub fn cancel_page(&mut self, i: usize) {
        if let Ok(p) = &mut self.publisher {
            p.control.cancel(i);
        }
        if self.sent[i].take().is_some() {
            if let Ok(p) = &mut self.publisher {
                p.send(i, 0, [0; 10]);
            }
        }
    }
    fn commit(&mut self, w: &mut Window, cx: &mut Context<Self>) -> Result<(), String> {
        // Close the gap between a native Apply and the next CC timer tick.
        if self.controls[1].dirty(cx) {
            self.pull_settings(1, w, cx);
        }
        if self.controls[1].conflict().is_some() {
            return Err("Resolve the audio conflict before applying.".into());
        }
        let (video, video_values) = self.controls[0]
            .patch(0, cx)
            .map_err(|e| format!("VR · {e}"))?;
        let (audio, audio_values) = self.controls[1]
            .patch(1, cx)
            .map_err(|e| format!("AR · {e}"))?;
        let vr = &self.controls[0];
        let publish_stats = crate::statistics::prepare(&vr.fields, &vr.before, &video_values)?;
        let shortcut = self.shortcut.patch();
        if !shortcut.is_empty()
            && let Some(e) = &self.controls[0].error
        {
            return Err(e.clone());
        }
        if !shortcut.is_empty() {
            check_access(0)?;
        }
        config::save_all(&[
            (crate::shortcut::PAGE, &self.shortcut.raw, &shortcut),
            (0, &self.controls[0].raw, &video),
            (1, &self.controls[1].raw, &audio),
        ])?;
        publish_stats();
        self.shortcut.committed(shortcut);
        for (i, after) in [&video_values, &audio_values].into_iter().enumerate() {
            let c = &self.controls[i];
            if c.error.is_some() {
                continue;
            }
            if let Ok(p) = &mut self.publisher {
                if let Some(data) =
                    crate::control_live::Snapshot::collect(i, &c.fields, &c.before, |j| after[j])
                {
                    p.control.update(i, data, true);
                }
            }
            if let (Ok(p), Some(values)) = (&mut self.publisher, self.controls[i].preview(i, cx)) {
                p.send(i, 2, values);
                self.sent[i] = None;
            }
        }
        self.cancel_live();
        // Advance both snapshots only after the transaction and live publication.
        for (page, (patch, values)) in [(video, video_values), (audio, audio_values)]
            .into_iter()
            .enumerate()
        {
            let c = &mut self.controls[page];
            config::merge(&mut c.raw, patch);
            if page == 1 && !values.is_empty() {
                let count = c.count(cx);
                for (j, f) in c.fields.iter().enumerate() {
                    if audio_sync::hidden(f.key, c.linked, count)
                        && c.raw_editor(j, cx) != values[j]
                    {
                        c.editors[j] = Controls::make_editor(f, values[j], c.inches, w, cx);
                    }
                }
                c.conflicts.clear();
            }
            c.before = values;
            self.presets.update_current(page, c);
        }
        Ok(())
    }
    pub fn apply(&mut self, w: &mut Window, cx: &mut Context<Self>) -> bool {
        let result = self.commit(w, cx);
        let saved = result.is_ok();
        self.message = result.err().unwrap_or_default();
        cx.notify();
        saved
    }
    fn editor(&self, i: usize, hint: Option<&str>, cx: &Context<Self>) -> Div {
        let page = self.page;
        let c = &self.controls[page];
        let f = c.fields[i];
        let v = if let Editor::Pick(v) = &c.editors[i] {
            *v
        } else {
            0.
        };
        let id = page * 1000 + i;
        let view = cx.entity().downgrade();
        let title = if c.linked && f.key == "LeftDistance" {
            "Listening distance (cm)".into()
        } else if c.linked && f.key == "LeftToe" {
            "Toe-in (°)".into()
        } else if let Some(n) = driver(f.key) {
            format!("Driver {}  ·  {}", n + 1, f.label)
        } else {
            f.label.trim_end_matches(" (%)").to_owned()
        };
        let title = if c.inches {
            title.replace("(cm)", "(in)")
        } else {
            title
        };
        let locked = self.editing_preset() || !c.enabled(f.key, cx);
        let base = row().child(div().flex_1().min_w_0().child(title));
        match (&c.editors[i], f.kind) {
            (_, Kind::Toggle) => {
                base.child(Toggle::new(("toggle", id)).checked(v != 0.).on_change(
                    move |on, _, cx| {
                        let _ = view.update(cx, |s, cx| {
                            if s.editing_preset()
                                || !s.controls[page].enabled(s.controls[page].fields[i].key, cx)
                            {
                                return;
                            }
                            let c = &mut s.controls[page];
                            if page == 0
                                && crate::statistics::is_stat(c.fields[i].key)
                                && !c.pending_stats(cx)
                            {
                                if c.error.is_some() {
                                    return;
                                }
                                match crate::statistics::save(
                                    &mut c.raw,
                                    &c.fields,
                                    &mut c.before,
                                    i,
                                    on,
                                ) {
                                    Err(e) => {
                                        s.message = e;
                                        cx.notify();
                                        return;
                                    }
                                    Ok(()) => s.message.clear(),
                                }
                            }
                            if let Some(editor) = c.editors.get_mut(i) {
                                *editor = Editor::Pick(if on { 1. } else { 0. });
                            }
                            cx.notify()
                        });
                    },
                ))
            }
            (_, Kind::Choice(items)) => {
                let mut options = items
                    .iter()
                    .map(|&(k, t)| (k, t.to_string()))
                    .collect::<Vec<_>>();
                if !items.iter().any(|&(k, _)| k as f64 == v) {
                    options.push((v as i32, "Legacy (kept)".into()))
                }
                let label = options
                    .iter()
                    .find(|(k, _)| *k == v as i32)
                    .map(|(_, l)| l.clone())
                    .unwrap_or_default();
                base.child(
                    Button::new(("choice", id))
                        .ghost()
                        .p_0()
                        .w(px(162.))
                        .h(px(25.))
                        .child(
                            crate::presets::chip(label, self.accent(), false)
                                .w(px(162.))
                                .child(div().flex_1())
                                .child("⌄"),
                        )
                        .dropdown_menu(move |mut menu, _, _| {
                            for (key, text) in &options {
                                let n = *key;
                                let weak = view.clone();
                                menu = menu.item(
                                    PopupMenuItem::new(text.clone())
                                        .checked(n == v as i32)
                                        .on_click(move |_, _, cx| {
                                            let _ = weak.update(cx, |s, cx| {
                                                if s.editing_preset()
                                                    || !s.controls[page]
                                                        .enabled(s.controls[page].fields[i].key, cx)
                                                {
                                                    return;
                                                }
                                                if let Some(editor) =
                                                    s.controls[page].editors.get_mut(i)
                                                {
                                                    *editor = Editor::Pick(n.into());
                                                }
                                                cx.notify()
                                            });
                                        }),
                                );
                            }
                            menu
                        }),
                )
            }
            (Editor::Numeric(number), _) => base
                .when_some(hint, |d, text| {
                    d.child(
                        div()
                            .flex_none()
                            .text_size(px(11.))
                            .pr_1()
                            .text_color(rgb(0xff8278))
                            .child(text.to_owned()),
                    )
                })
                .child(number.render(id, locked, hint.is_some(), cx)),
            _ => base,
        }
    }
    pub fn settings(&self, cx: &Context<Self>) -> Div {
        let c = &self.controls[self.page];
        let mut list = div().flex().flex_col().gap_2().pb_2();
        if c.before.is_empty() {
            return list.child("Settings unavailable. Reopen after resolving the error.");
        }
        let count = c.count(cx);
        let hints = if self.page == 1 && self.speaker_cache.invalid {
            let mut draft = c.before.clone();
            for slot in speaker_limits::SPACING..=speaker_limits::EAR {
                draft[slot] = c.value(slot, cx);
            }
            crate::audio::placement_hints(
                &c.raw,
                &c.fields,
                &draft,
                c.linked,
                c.inches,
                c.last_measurement,
            )
        } else {
            Hints::default()
        };
        for name in self.layout.groups(self.page, &c.fields) {
            if !self.layout.visible(self.page, name) {
                continue;
            }
            let mut card = div().flex_none().flex().flex_col().child(
                div()
                    .flex()
                    .items_center()
                    .gap_2()
                    .h(px(26.))
                    .text_color(rgb(self.accent()))
                    .text_sm()
                    .font_weight(FontWeight::SEMIBOLD)
                    .child(if name == "Statistics & Diagnostics" {
                        "Statistics"
                    } else {
                        name
                    })
                    .child(div().flex_1().h(px(1.)).bg(rgba(0xffffff32)))
                    .when(name == "Speaker Calibration", |d| {
                        d.children([("cm", false), ("in", true)].map(|(label, inches)| {
                            crate::presets::chip(label.into(), self.accent(), c.inches == inches)
                                .id(label)
                                .on_click(cx.listener(move |s, _, w, cx| {
                                    let c = &mut s.controls[1];
                                    if c.inches == inches {
                                        return;
                                    }
                                    let mut lengths = Vec::new();
                                    let count = c.count(cx);
                                    for (i, f) in c.fields.iter().enumerate() {
                                        if f.label.ends_with("(cm)")
                                            && let Editor::Numeric(n) = &c.editors[i]
                                        {
                                            let v = audio_sync::length_for_units(
                                                f.key,
                                                n.value(cx),
                                                c.linked,
                                                count,
                                                c.before[i],
                                                c.value(i, cx),
                                            );
                                            if !v.is_finite() {
                                                s.message = format!(
                                                    "Check {} before switching units.",
                                                    f.key
                                                );
                                                cx.notify();
                                                return;
                                            }
                                            lengths.push((i, v));
                                        }
                                    }
                                    for (i, v) in lengths {
                                        c.editors[i] =
                                            Controls::make_editor(&c.fields[i], v, inches, w, cx);
                                    }
                                    c.inches = inches;
                                    s.layout.inches = inches;
                                    s.message = s.layout.save().err().unwrap_or_default();
                                    cx.notify();
                                }))
                        }))
                    })
                    .when(name == "On-Screen Display", |d| {
                        d.child(
                            crate::presets::chip("Preview".into(), self.accent(), false)
                                .id("preview-osd")
                                .on_click(cx.listener(|s, _, _, cx| {
                                    let c = &s.controls[0];
                                    let read = |key: &str| {
                                        c.fields
                                            .iter()
                                            .position(|f| f.key == key)
                                            .map(|i| c.value(i, cx) as u32)
                                            .unwrap_or_default()
                                    };
                                    s.message = check_access(0)
                                        .and_then(|_| {
                                            crate::statistics::replay(
                                                read("PlaybackBadgeCorner"),
                                                read("ShowStartupLogo") != 0,
                                            )
                                        })
                                        .err()
                                        .unwrap_or_default();
                                    cx.notify();
                                })),
                        )
                    })
                    .when(name == "Statistics & Diagnostics", |d| {
                        d.child(div().text_xs().child(if c.pending_stats(cx) {
                            "Pending"
                        } else {
                            "Auto-save"
                        }))
                    }),
            );
            if name == "Speaker Calibration" {
                if let Some(i) = c.fields.iter().position(|f| f.key == "SpeakerCalibration") {
                    card = card.child(self.editor(i, None, cx));
                    if c.value(i, cx) == 0. {
                        card = card.child(
                            div()
                                .text_xs()
                                .text_color(rgb(0xffd492))
                                .child("Calibration off · Shown for reference only"),
                        );
                    }
                }
                let saved = self.speaker_cache.values().unwrap_or(&c.before);
                let distances = [saved[speaker_limits::LEFT], saved[speaker_limits::RIGHT]];
                card = match self.speaker_cache.estimate(self.plot_mode, self.plot_rate) {
                    Some((geometry, curves)) => card
                        .child(crate::speaker_diagram::diagram(
                            geometry,
                            distances,
                            c.inches,
                            self.speaker_cache.invalid,
                        ))
                        .child(crate::speaker_plot::plot(
                            curves,
                            self.plot_mode,
                            self.plot_rate,
                            self.speaker_cache.invalid,
                            cx,
                        )),
                    None => card.child(
                        div()
                            .h(px(300.))
                            .flex()
                            .items_center()
                            .justify_center()
                            .text_sm()
                            .text_color(rgb(0xffd492))
                            .child("Check distances, ear offset and driver sizes."),
                    ),
                };
                let view = cx.entity().downgrade();
                card = card.child(
                    row()
                        .child(div().flex_1().child("Symmetrical placement"))
                        .child(Toggle::new("linked").checked(c.linked).on_change(
                            move |on, _, cx| {
                                let _ = view.update(cx, |s, cx| {
                                    s.controls[1].linked = on;
                                    s.controls[1].last_measurement = None;
                                    cx.notify()
                                });
                            },
                        )),
                );
            }
            if name == "VR Projection" {
                card = card.child(
                    div()
                        .text_xs()
                        .child("Requires a matching profile in VRProfiles."),
                )
            }
            for (start, f) in c.fields.iter().enumerate() {
                if f.group != name || f.rules.hidden || f.key == "SpeakerCalibration" {
                    continue;
                }
                if driver(f.key) == Some(0) {
                    let saved = self.speaker_cache.values().unwrap_or(&c.before);
                    let shown = c
                        .fields
                        .iter()
                        .position(|f| f.key == "DriverCount")
                        .map_or(count, |j| saved[j] as usize);
                    let diameters = c
                        .fields
                        .iter()
                        .enumerate()
                        .filter(|(_, f)| driver(f.key).is_some_and(|n| n < shown))
                        .map(|(i, _)| saved[i])
                        .collect();
                    if let Some(h) = c.fields.iter().position(|f| f.key == "CabinetHeight") {
                        card = card.child(crate::speaker_diagram::cabinet(
                            saved[h], diameters, c.inches,
                        ));
                    }
                }
                if !(c.linked && matches!(c.fields[start].key, "RightDistance" | "RightToe"))
                    && !driver(c.fields[start].key).is_some_and(|n| n >= count)
                {
                    card = card.child(self.editor(start, hints.get(start), cx).when(
                        !c.enabled(f.key, cx),
                        |d| {
                            d.relative()
                                .opacity(0.48)
                                .child(div().absolute().inset_0().block_mouse_except_scroll())
                        },
                    ))
                }
            }
            list = list.child(card);
        }
        list.when(self.editing_preset(), |d| {
            d.relative()
                .opacity(0.45)
                .child(div().absolute().inset_0().block_mouse_except_scroll())
        })
    }
}

#[cfg(test)]
mod package_tests {
    use super::video_assets;

    #[test]
    fn optional_assets_are_independent() {
        assert_eq!(video_assets(|_| true), (true, None));
        assert_eq!(video_assets(|p| p != "RESEARCH-ONLY.txt"), (false, None));
        let (depth, warning) = video_assets(|p| !p.contains("/mfg/"));
        assert!(depth && warning.unwrap().contains("DLSS MFG"));
        let (depth, warning) = video_assets(|p| !p.ends_with("DirectML.dll"));
        let warning = warning.unwrap();
        assert!(
            !depth && warning.contains("Depth Estimation") && warning.contains("Color Enhancement")
        );
        assert!(!warning.contains("DLSS"));
    }
}
