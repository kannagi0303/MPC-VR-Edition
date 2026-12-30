use crate::registration::{RENDERERS, State, Status, batch};
use ::gpui::{
    FontWeight, Image, ImageFormat, component::scroll::ScrollableElement, img, prelude::*,
};
use std::sync::Arc;

const GOLD: u32 = 0xffd492;
const ICE: u32 = 0x94daff;
const MUTED: u32 = 0xa6b8cc;

// The Settings scroll handle indexes direct children. Build navigation and
// content from the same list, including when the VR shortcut is unavailable.
#[derive(Clone, Copy, PartialEq)]
enum SettingsRow {
    Setup,
    Shortcut,
    Order,
    Renderer(usize),
    Refresh,
}

fn settings_rows(shortcut: bool, setup: bool) -> impl Iterator<Item = SettingsRow> {
    use SettingsRow::*;
    setup
        .then_some(Setup)
        .into_iter()
        .chain(shortcut.then_some(Shortcut))
        .chain([Order, Renderer(0), Renderer(1), Refresh])
}

fn registration_index(shortcut: bool, setup: bool, page: usize) -> Option<usize> {
    settings_rows(shortcut, setup).position(|row| row == SettingsRow::Renderer(page))
}

#[derive(Clone, Copy, PartialEq)]
enum RegistrationAction {
    Single(usize),
    Selected([bool; 2]),
}

fn registration_notice(state: State, available: bool) -> Option<(&'static str, u32)> {
    const CORAL: u32 = 0xff9187;
    match state {
        State::Local => None,
        State::Free if available => Some(("Not registered. Register for playback.", GOLD)),
        State::Free => None,
        State::Original => Some(("Original MPC Video Renderer detected.", CORAL)),
        State::UnknownVideo => Some(("Video registration conflict.", CORAL)),
        State::Other => Some(("Another copy is registered.", CORAL)),
        State::Missing => Some(("Renderer not installed.", MUTED)),
        State::Error => Some(("Could not check registration.", CORAL)),
    }
}

pub struct Panel {
    pub plot_mode: usize,
    pub speaker_cache: crate::audio::PlotCache,
    pub plot_rate: crate::audio::PlotRate,
    rate_reader: crate::status::AudioRate,
    stamps: [Option<u64>; 2],
    refresh: [bool; 2],
    pub shortcut: crate::shortcut::Shortcut,
    pub page: usize,
    pub publisher: Result<crate::live::Publisher, String>,
    pub sent: [Option<[u32; 10]>; 2],

    fade: crate::transition::Fade,
    confirm: Option<RegistrationAction>,
    selected_renderers: [bool; 2],
    managing: bool,
    registration_target: Option<usize>,
    pub layout: crate::layout::Layout,
    pub presets: crate::presets::Presets,
    scroll: [::gpui::ScrollHandle; 3],
    pub controls: [crate::settings::Controls; 2],
    banners: [Arc<Image>; 2],
    statuses: [Status; 2],
    busy: bool,
    pub message: String,
}
impl Panel {
    pub fn new(w: &mut Window, cx: &mut Context<Self>) -> Self {
        let statuses = RENDERERS.map(|r| r.inspect());
        let layout = crate::layout::Layout::load(w);
        let controls: [_; 2] = std::array::from_fn(|i| {
            crate::settings::Controls::load(i, statuses[i].state, layout.inches, w, cx)
        });
        let publisher = crate::live::Publisher::new(controls.each_ref().map(|c| c.error.is_none()));
        {
            let executor = cx.background_executor().clone();
            cx.spawn(async move |this, cx| {
                loop {
                    executor.timer(std::time::Duration::from_millis(500)).await;
                    if this
                        .update(cx, |s, cx| {
                            for i in 0..2 {
                                if s.publisher.as_ref().is_ok_and(|p| p.control.previewing(i))
                                    && let Err(e) = crate::registration::check_access(i)
                                {
                                    s.cancel_page(i);
                                    s.controls[i].error = Some(e);
                                    cx.notify();
                                }
                                if s.controls[i].error.is_none()
                                    && let Some(stamp) = crate::config::write_stamp(i)
                                    && s.stamps[i] != Some(stamp)
                                {
                                    s.refresh[i] = true;
                                    cx.notify();
                                }
                            }
                            if s.poll_audio_rate() {
                                cx.notify();
                            }
                            if let Ok(p) = &mut s.publisher {
                                if p.heartbeat() {
                                    cx.notify();
                                }
                            }
                        })
                        .is_err()
                    {
                        break;
                    }
                }
            })
            .detach();
        }
        let page = usize::from(controls[0].error.is_some() && controls[1].error.is_none());
        let mut fade = crate::transition::Fade::default();
        fade.select(page, true);
        let banner = |data: &[u8]| Arc::new(Image::from_bytes(ImageFormat::Jpeg, data.to_vec()));
        let mut panel = Self {
            stamps: [None; 2],
            plot_mode: 0,
            plot_rate: Default::default(),
            rate_reader: Default::default(),
            speaker_cache: Default::default(),
            refresh: [false; 2],
            shortcut: crate::shortcut::Shortcut::load(cx),
            page,
            publisher,
            sent: [None; 2],

            fade,
            confirm: None,
            selected_renderers: [true; 2],
            managing: batch::available(
                statuses.each_ref().map(|s| s.state),
                controls.each_ref().map(|c| c.error.is_none()),
            ),
            registration_target: None,
            layout,
            presets: crate::presets::Presets::new(&controls),
            scroll: Default::default(),
            controls,
            banners: [
                banner(include_bytes!("../assets/lake-0.jpg")),
                banner(include_bytes!("../assets/lake-1.jpg")),
            ],
            statuses,
            busy: false,
            message: String::new(),
        };
        panel.poll_audio_rate();
        panel
    }
    fn poll_audio_rate(&mut self) -> bool {
        if self.page != 1
            || self.managing
            || self.controls[1].error.is_some()
            || !self.layout.visible(1, "Speaker Calibration")
        {
            return false;
        }
        let rate = crate::audio::PlotRate(self.rate_reader.poll());
        let changed = self.plot_rate != rate;
        self.plot_rate = rate;
        changed
    }
    fn refresh_components(&mut self, w: &mut Window, cx: &mut Context<Self>) {
        self.refresh = [true; 2];
        self.statuses = RENDERERS.map(|r| r.inspect());
        for i in 0..2 {
            let state = self.statuses[i].state;
            if let Err(e) = state
                .access(RENDERERS[i].file)
                .and_then(|_| crate::compat::check(i))
            {
                self.cancel_page(i);
                self.controls[i].error = Some(e);
            } else if self.controls[i].before.is_empty() {
                self.controls[i] =
                    crate::settings::Controls::load(i, state, self.layout.inches, w, cx);
                self.presets.reload(i, &self.controls[i]);
            } else {
                self.controls[i].error = None;
            }
        }
        let available = self.controls.each_ref().map(|c| c.error.is_none());
        if self.publisher.is_err() || !available.contains(&true) {
            self.publisher = crate::live::Publisher::new(available);
        }
    }
    pub fn pull_settings(&mut self, page: usize, w: &mut Window, cx: &mut Context<Self>) {
        self.refresh[page] = false;
        if self.controls[page].error.is_some() {
            return;
        }
        let Some(stamp) = crate::config::write_stamp(page) else {
            return;
        };
        match self.controls[page].refresh_settings(page, stamp, w, cx) {
            Ok(rematch) => {
                self.stamps[page] = Some(stamp);
                if let Some(rematch) = rematch {
                    self.presets
                        .external_save(page, &self.controls[page], rematch);
                    if let Ok(p) = &mut self.publisher {
                        p.control.status[page] = "";
                    }
                    if self.page != page {
                        self.sync_page_preview(page, cx);
                    }
                }
            }
            Err(e) => self.message = e,
        }
    }
    fn setup_available(&self) -> bool {
        batch::available(
            self.statuses.each_ref().map(|s| s.state),
            self.controls.each_ref().map(|c| c.error.is_none()),
        )
    }
    fn change(&mut self, action: RegistrationAction, cx: &mut Context<Self>) {
        if self.busy || !self.managing || self.confirm != Some(action) {
            return;
        }
        if let RegistrationAction::Selected(selected) = action
            && (!self.setup_available()
                || selected != self.selected_renderers
                || !selected.contains(&true))
        {
            return;
        }
        self.confirm = None;
        let states = self.statuses.each_ref().map(|s| s.state);
        self.busy = true;
        self.message = "Waiting for Windows approval…".into();
        cx.notify();
        let task = cx.background_executor().spawn(async move {
            match action {
                RegistrationAction::Single(i) => RENDERERS[i].change(states[i]),
                RegistrationAction::Selected(selected) => batch::register(selected),
            }
        });
        cx.spawn(async move |this, cx| {
            let result = task.await;
            let _ = this.update(cx, |this, cx| {
                this.confirm = None;
                this.statuses = RENDERERS.map(|r| r.inspect());
                this.busy = false;
                if let RegistrationAction::Selected(selected) = action {
                    if result.is_ok() {
                        this.page = usize::from(!selected[0]);
                        this.managing = false;
                        this.registration_target = None;
                        this.fade.select(this.page, cx.reduce_motion());
                    } else if !this.setup_available() {
                        let incomplete = this.statuses.iter().position(|s| s.state != State::Local);
                        this.open_settings(incomplete, cx);
                    } else {
                        this.scroll[2].scroll_to_top_of_item(0);
                    }
                }
                this.message = result.unwrap_or_else(|e| e);
                cx.notify();
            });
        })
        .detach();
    }

    pub fn accent(&self) -> u32 {
        if self.page == 0 { GOLD } else { ICE }
    }
    fn title(&self, w: &Window, cx: &Context<Self>) -> Div {
        let mut bar = div()
            .relative()
            .flex()
            .items_center()
            .h(px(28.))
            .flex_none()
            .bg(rgb(0x081421))
            .text_sm()
            .child(
                div()
                    .id("drag")
                    .window_control_area(WindowControlArea::Drag)
                    .flex_1()
                    .h_full()
                    .flex()
                    .items_center()
                    .pl_2()
                    .gap_2()
                    .child(
                        div()
                            .font_weight(FontWeight::BOLD)
                            .text_color(rgb(self.accent()))
                            .child("MPC"),
                    )
                    .child("Control Center"),
            )
            .child(
                div()
                    .id("pin")
                    .flex()
                    .items_center()
                    .justify_center()
                    .h_full()
                    .w(px(32.))
                    .cursor_pointer()
                    .bg(rgba(if self.layout.pinned {
                        (self.accent() << 8) | 42
                    } else {
                        0x00000000
                    }))
                    .hover(|s| s.bg(rgb(0x31527a)))
                    .text_color(rgb(if self.layout.pinned {
                        self.accent()
                    } else {
                        MUTED
                    }))
                    .font_family("Segoe MDL2 Assets")
                    .child(if self.layout.pinned {
                        "\u{E77A}"
                    } else {
                        "\u{E718}"
                    })
                    .on_click(cx.listener(|s, _, w, cx| {
                        s.message = match s.layout.toggle(w) {
                            Ok(()) => if s.layout.pinned {
                                "Always on top"
                            } else {
                                "Always on top off"
                            }
                            .into(),
                            Err(e) => e,
                        };
                        cx.notify()
                    })),
            );
        for (j, (symbol, area)) in [
            ("–", WindowControlArea::Min),
            (
                if w.is_maximized() { "❐" } else { "□" },
                WindowControlArea::Max,
            ),
            ("×", WindowControlArea::Close),
        ]
        .into_iter()
        .enumerate()
        {
            bar = bar.child(
                div()
                    .id(("caption", j))
                    .window_control_area(area)
                    .w(px(30.))
                    .h_full()
                    .flex()
                    .items_center()
                    .justify_center()
                    .text_sm()
                    .hover(move |s| s.bg(rgba(if j == 2 { 0xd53548ff } else { 0xffffff24 })))
                    .child(symbol)
                    .on_click(cx.listener(move |s, _, w, cx| {
                        // The Windows non-client handler also handles unconsumed clicks.
                        cx.stop_propagation();
                        match j {
                            0 => w.minimize_window(),
                            1 => w.zoom_window(),
                            _ => {
                                s.cancel_live();
                                w.remove_window()
                            }
                        }
                    })),
            );
        }
        bar
    }
    fn notice(&self, i: usize) -> Option<(&'static str, u32)> {
        registration_notice(self.statuses[i].state, self.controls[i].error.is_none())
    }

    fn open_settings(&mut self, target: Option<usize>, cx: &mut Context<Self>) {
        if self.editing_preset() || self.busy {
            return;
        }
        self.confirm = None;
        self.managing = true;
        self.registration_target = target;
        if let Some(i) = target
            && let Some(index) =
                registration_index(self.controls[0].error.is_none(), self.setup_available(), i)
        {
            self.scroll[2].scroll_to_top_of_item(index);
        } else if self.setup_available() {
            self.scroll[2].scroll_to_top_of_item(0);
        }
        self.message = concat!("Control Center v", env!("CARGO_PKG_VERSION")).into();
        cx.notify();
    }

    fn notice_bar(
        &self,
        text: &'static str,
        color: u32,
        cx: &Context<Self>,
    ) -> impl IntoElement + use<> {
        let locked = self.editing_preset() || self.busy;
        div()
            .id("registration-notice")
            .relative()
            .flex_none()
            .flex()
            .items_center()
            .gap_2()
            .h(px(27.))
            .px_3()
            .bg(rgba(0x091522f2))
            .text_size(px(12.))
            .text_color(rgb(color))
            .when(locked, |d| d.opacity(0.55))
            .when(!locked, |d| {
                d.cursor_pointer()
                    .hover(|s| s.bg(rgba(0x172334fa)))
                    .on_click(cx.listener(|s, _, _, cx| s.open_settings(Some(s.page), cx)))
            })
            .child(div().absolute().inset_0().bg(rgba((color << 8) | 0x13)))
            .child(div().size(px(6.)).rounded_full().bg(rgb(color)))
            .child(div().flex_1().child(text))
            .child(div().font_family("Segoe MDL2 Assets").child("\u{E713}"))
            .child(div().font_weight(FontWeight::SEMIBOLD).child("Settings"))
            .child(
                div()
                    .font_family("Segoe MDL2 Assets")
                    .text_size(px(9.))
                    .child("\u{E76C}"),
            )
    }

    fn setup_card(&self, cx: &Context<Self>) -> Div {
        use crate::presets::chip;
        let selected = self.selected_renderers;
        let action = RegistrationAction::Selected(selected);
        let confirming = self.confirm == Some(action);
        let ready = !self.busy && selected.contains(&true);
        let choices = ["Video Renderer", "Audio Renderer"]
            .into_iter()
            .enumerate()
            .map(|(i, name)| {
                let mark = if selected[i] { "✓" } else { "○" };
                chip(format!("{mark}  {name}"), [GOLD, ICE][i], selected[i])
                    .flex_1()
                    .id(("setup-option", i))
                    .on_click(cx.listener(move |s, _, _, cx| {
                        if !s.busy && s.managing && s.setup_available() {
                            s.confirm = None;
                            s.selected_renderers[i] = !s.selected_renderers[i];
                            cx.notify();
                        }
                    }))
            });
        let label = match (confirming, selected) {
            (false, _) => "Register selected…",
            (true, [true, true]) => "Confirm both",
            (true, [true, false]) => "Confirm video",
            _ => "Confirm audio",
        };
        div()
            .flex()
            .flex_col()
            .gap_2()
            .p_2()
            .rounded_lg()
            .bg(rgba(0x0e192ae8))
            .border_1()
            .border_color(rgb(self.accent()))
            .child(
                div()
                    .text_sm()
                    .text_color(rgb(self.accent()))
                    .child("Renderer Registration"),
            )
            .child(
                div()
                    .text_xs()
                    .text_color(rgb(MUTED))
                    .child("Close your player, then choose one or both renderers."),
            )
            .child(div().flex().gap_2().children(choices))
            .child(
                div()
                    .flex()
                    .items_center()
                    .gap_2()
                    .justify_end()
                    .when(confirming, |d| {
                        d.child(
                            chip("Cancel".into(), self.accent(), false)
                                .id("setup-cancel")
                                .on_click(cx.listener(|s, _, _, cx| {
                                    s.confirm = None;
                                    cx.notify();
                                })),
                        )
                    })
                    .child(
                        chip(label.into(), self.accent(), true)
                            .id("setup-register")
                            .when(!ready, |d| d.opacity(0.45).cursor_default())
                            .when(ready, |d| {
                                d.on_click(cx.listener(move |s, _, _, cx| {
                                    if s.busy
                                        || !s.managing
                                        || !s.setup_available()
                                        || selected != s.selected_renderers
                                    {
                                        return;
                                    }
                                    if confirming {
                                        s.change(action, cx);
                                    } else {
                                        s.confirm = Some(action);
                                        cx.notify();
                                    }
                                }))
                            }),
                    ),
            )
    }
    fn registration(&self, i: usize, cx: &Context<Self>) -> Div {
        let s = &self.statuses[i];
        let label = match s.state {
            State::Local => "Registered",
            State::Free => "Not registered",
            State::Other => "Registered elsewhere",
            State::Original => "MPC-VR conflict",
            State::UnknownVideo => "Registration conflict",
            State::Missing => "File missing",
            State::Error => "Registry error",
        };
        let action = match self.statuses[i].state {
            State::Local => Some("Unregister"),
            State::Free if self.controls[i].error.is_none() => Some("Register"),
            _ => None,
        };
        let mut manage = div().flex().items_center().gap_2().flex_none();
        if let Some(name) = action {
            if self.confirm == Some(RegistrationAction::Single(i)) {
                manage = manage
                    .child(
                        crate::presets::chip("Cancel".into(), self.accent(), false)
                            .min_w(px(70.))
                            .id("cancel")
                            .on_click(cx.listener(|s, _, _, cx| {
                                s.confirm = None;
                                cx.notify()
                            })),
                    )
                    .child(
                        crate::presets::chip(
                            format!("Confirm {}", name.to_lowercase()),
                            self.accent(),
                            true,
                        )
                        .min_w(px(70.))
                        .id(("confirm", i))
                        .on_click(cx.listener(move |s, _, _, cx| {
                            s.change(RegistrationAction::Single(i), cx)
                        })),
                    );
            } else {
                manage = manage.child(
                    crate::presets::chip(format!("{name}…"), self.accent(), false)
                        .min_w(px(70.))
                        .id(("manage", i))
                        .when(self.busy, |d| d.opacity(0.45))
                        .on_click(cx.listener(move |s, _, _, cx| {
                            if s.managing && !s.busy {
                                s.confirm = Some(RegistrationAction::Single(i));
                                cx.notify()
                            }
                        })),
                );
            }
        }
        let warning = match self.statuses[i].state {
            State::Original => {
                Some("Likely original MPC Video Renderer. Unregister it first, then refresh.")
            }
            State::UnknownVideo => Some(
                "Another filter owns the MPC-VR registration. Check its path before switching.",
            ),
            State::Other => {
                Some("Another Edition is registered. Unregister that copy first, then refresh.")
            }
            _ => None,
        };

        div()
            .flex()
            .flex_col()
            .gap_1()
            .rounded_lg()
            .p_2()
            .bg(rgba(0x0e192ae8))
            .when(self.registration_target == Some(i), |d| {
                d.border_1().border_color(rgb(self.accent()))
            })
            .text_sm()
            .child(
                div()
                    .flex()
                    .items_center()
                    .child(
                        div()
                            .flex_1()
                            .text_color(rgb(if i == 0 { GOLD } else { ICE }))
                            .child(if i == 0 {
                                "Video Renderer"
                            } else {
                                "Audio Renderer"
                            }),
                    )
                    .child(label),
            )
            .child(
                div()
                    .text_xs()
                    .text_color(rgb(MUTED))
                    .child(self.statuses[i].version.clone()),
            )
            .child(div().text_xs().child(self.statuses[i].detail.clone()))
            .children(
                self.controls[i]
                    .error
                    .clone()
                    .map(|e| div().text_color(rgb(GOLD)).text_xs().child(e)),
            )
            .children(
                self.controls[i]
                    .package_warning
                    .clone()
                    .map(|e| div().text_color(rgb(GOLD)).text_xs().child(e)),
            )
            .children(warning.map(|t| div().text_color(rgb(GOLD)).text_xs().child(t)))
            .child(manage)
    }
    fn tabs(&self, cx: &Context<Self>) -> Div {
        let mut bar = div()
            .flex()
            .when(self.editing_preset() || self.busy, |d| d.opacity(0.5))
            .h(px(31.))
            .flex_none()
            .bg(rgba(0x091522e8));
        for (i, label) in ["Video Renderer", "Audio Renderer", "⚙"]
            .into_iter()
            .enumerate()
        {
            let selected = if self.managing {
                i == 2
            } else {
                self.page == i
            };
            let color = if i == 0 {
                GOLD
            } else if i == 1 {
                ICE
            } else {
                0xffffff
            };
            // An intentionally absent renderer is not a pending registration.
            let warn = i == 2
                && (0..2).any(|page| {
                    self.statuses[page].state != State::Missing && self.notice(page).is_some()
                });
            bar = bar.child(
                div()
                    .id(("tab", i))
                    .relative()
                    .flex()
                    .h_full()
                    .items_center()
                    .justify_center()
                    .cursor_pointer()
                    .when(i != 2, |d| d.flex_1())
                    .when(i == 2, |d| d.w(px(38.)))
                    .text_sm()
                    .font_weight(FontWeight::SEMIBOLD)
                    .when(selected, |d| {
                        d.bg(rgba(0xffffff16))
                            .border_b_2()
                            .border_color(rgb(color))
                            .text_color(rgb(color))
                            .child(glass(Glass::Player, 0.))
                    })
                    .hover(|d| d.bg(rgba(0xffffff18)))
                    .gap_1()
                    .when(i < 2, |d| {
                        d.child(
                            div()
                                .font_family("Segoe MDL2 Assets")
                                .text_color(rgb(color))
                                .child(if i == 0 { "\u{E714}" } else { "\u{E8D6}" }),
                        )
                    })
                    .child(label)
                    .when(warn, |d| {
                        d.child(
                            div()
                                .absolute()
                                .right_1()
                                .top_1()
                                .size(px(6.))
                                .rounded_full()
                                .bg(rgb(GOLD)),
                        )
                    })
                    .on_click(cx.listener(move |s, _, _, cx| {
                        s.confirm = None;
                        if s.editing_preset() || s.busy {
                            return;
                        }
                        if i == 2 {
                            s.open_settings(None, cx);
                            return;
                        }
                        s.managing = false;
                        s.registration_target = None;
                        if i != s.page {
                            s.fade.select(i, cx.reduce_motion());
                            s.page = i
                        }
                        s.poll_audio_rate();
                        s.message.clear();
                        cx.notify()
                    })),
            );
        }
        bar
    }
}
use ::gpui::{Div, ObjectFit, WindowControlArea};
impl Render for Panel {
    fn render(&mut self, w: &mut Window, cx: &mut Context<Self>) -> impl IntoElement {
        if !self.editing_preset() && !self.busy {
            for i in 0..2 {
                if self.refresh[i] {
                    self.pull_settings(i, w, cx);
                }
            }
        }
        self.sync_preview(cx);
        let night = self.fade.opacity(w);
        let i = self.page;
        let n = if self.managing { 2 } else { i };
        let content = if self.managing {
            div().flex().flex_col().gap_2().children(
                settings_rows(self.controls[0].error.is_none(), self.setup_available()).map(
                    |row| {
                        match row {
                            SettingsRow::Setup => self.setup_card(cx),
                            SettingsRow::Shortcut => self.shortcut_row(w, cx),
                            SettingsRow::Order => self.order_panel(cx),
                            SettingsRow::Renderer(page) => self.registration(page, cx),
                            SettingsRow::Refresh => div().flex().child(
                                crate::presets::chip("Refresh".into(), self.accent(), false)
                                    .min_w(px(70.))
                                    .id("refresh")
                                    .when(self.busy, |d| d.opacity(0.45))
                                    .on_click(cx.listener(|s, _, w, cx| {
                                        s.confirm = None;
                                        if s.busy {
                                            return;
                                        }
                                        s.refresh_components(w, cx);
                                        s.message = "Registration status refreshed.".into();
                                        cx.notify()
                                    })),
                            ),
                        }
                        .flex_none()
                    },
                ),
            )
        } else if let Some(error) = &self.controls[i].error {
            div()
                .flex()
                .flex_col()
                .gap_2()
                .p_3()
                .child(
                    div()
                        .text_color(rgb(self.accent()))
                        .child(RENDERERS[i].file),
                )
                .child(div().text_sm().child(error.clone()))
        } else {
            div()
                .flex()
                .flex_col()
                .gap_1()
                .children(
                    self.controls[i]
                        .package_warning
                        .clone()
                        .map(|e| div().text_color(rgb(GOLD)).text_xs().child(e)),
                )
                .child(self.preset_bar(cx))
                .child(self.settings(cx))
        };
        let content = if self.managing {
            content.pr(px(14.))
        } else {
            div().child(content.pr(px(14.)))
        };
        let invalid_audio = self.speaker_cache.invalid && self.controls[1].error.is_none();
        let message = if invalid_audio && (n != 1 || !self.layout.visible(1, "Speaker Calibration"))
        {
            "Check Audio Renderer settings before applying.".into()
        } else if self.managing || self.controls[i].error.is_some() {
            self.message.clone()
        } else {
            self.publisher
                .as_ref()
                .err()
                .cloned()
                .unwrap_or_else(|| self.message.clone())
        };
        let can_reset = !self.busy && !self.editing_preset() && self.controls[i].error.is_none();
        let can_apply = !invalid_audio
            && !self.busy
            && !self.editing_preset()
            && (self.shortcut.dirty() || self.controls.iter().any(|c| c.dirty(cx)));
        let main = div()
            .flex()
            .flex_col()
            .flex_1()
            .min_h_0()
            .px_2()
            .pt_1()
            .bg(rgba(0x0a1625be))
            .child(
                div()
                    .relative()
                    .flex_1()
                    .min_h_0()
                    .mr(px(-6.))
                    .child(
                        content
                            .id(("scroll", n))
                            .size_full()
                            .track_scroll(&self.scroll[n])
                            .overflow_y_scroll(),
                    )
                    .vertical_scrollbar(&self.scroll[n])
                    .id(("scrollbar", n)),
            )
            .when_some(self.controls[1].conflict(), |d, (index, key)| {
                d.child(
                    div()
                        .flex()
                        .items_center()
                        .gap_1()
                        .py_1()
                        .text_xs()
                        .child(
                            div()
                                .flex_1()
                                .text_color(rgb(GOLD))
                                .child(format!("AR conflict · {key}")),
                        )
                        .children([("Use AR", true), ("Keep CC", false)].map(|(name, take)| {
                            crate::presets::chip(name.into(), ICE, false)
                                .id(name)
                                .on_click(cx.listener(move |s, _, w, cx| {
                                    if s.busy || s.editing_preset() {
                                        return;
                                    }
                                    s.controls[1].resolve(index, take, w, cx);
                                    s.message.clear();
                                    if !s.controls[1].dirty(cx) {
                                        s.presets.external_save(1, &s.controls[1], true);
                                    }
                                    s.sync_page_preview(1, cx);
                                    cx.notify();
                                }))
                        })),
                )
            })
            .when(!message.is_empty(), |d| {
                d.child(div().text_xs().py_1().child(message))
            })
            .child(
                div()
                    .flex()
                    .flex_none()
                    .h(px(36.))
                    .border_t_1()
                    .border_color(rgba(0xffffff20))
                    .gap_2()
                    .items_center()
                    .justify_end()
                    .when(!self.managing, |d| {
                        d.child(
                            crate::presets::chip("Default".into(), self.accent(), false)
                                .min_w(px(70.))
                                .id("renderer-defaults")
                                .when(!can_reset, |d| d.opacity(0.45).cursor_default())
                                .when(can_reset, |d| {
                                    d.on_click(cx.listener(|s, _, w, cx| {
                                        if !s.busy && !s.managing && !s.editing_preset() {
                                            s.restore_defaults(w, cx);
                                        }
                                    }))
                                }),
                        )
                        .child(div().flex_1())
                    })
                    .child(
                        crate::presets::chip("OK".into(), self.accent(), true)
                            .min_w(px(70.))
                            .id("ok")
                            .when(self.busy || self.editing_preset() || invalid_audio, |d| {
                                d.opacity(0.45).cursor_default()
                            })
                            .on_click(cx.listener(move |s, _, w, cx| {
                                if !s.busy && !s.editing_preset() && !invalid_audio {
                                    if s.apply(w, cx) {
                                        w.remove_window();
                                    }
                                }
                            })),
                    )
                    .child(
                        crate::presets::chip("Cancel".into(), self.accent(), false)
                            .min_w(px(70.))
                            .id("cancel-changes")
                            .on_click(cx.listener(|s, _, w, _| {
                                s.cancel_live();
                                w.remove_window()
                            })),
                    )
                    .child(
                        crate::presets::chip("Apply".into(), self.accent(), false)
                            .min_w(px(70.))
                            .id("apply-changes")
                            .when(!can_apply, |d| d.opacity(0.45).cursor_default())
                            .when(can_apply, |d| {
                                d.on_click(cx.listener(|s, _, w, cx| {
                                    if !s.busy && !s.editing_preset() {
                                        s.apply(w, cx);
                                    }
                                }))
                            }),
                    ),
            );
        div()
            .relative()
            .size_full()
            .font_family("Segoe UI")
            .bg(rgb(0x091420))
            .text_color(rgb(0xf7f8fc))
            .when(night < 1., |d| {
                d.child(
                    img(self.banners[0].clone())
                        .absolute()
                        .inset_0()
                        .size_full()
                        .object_fit(ObjectFit::Cover),
                )
            })
            .when(night > 0., |d| {
                d.child(
                    img(self.banners[1].clone())
                        .absolute()
                        .inset_0()
                        .size_full()
                        .object_fit(ObjectFit::Cover)
                        .opacity(night),
                )
            })
            .child(div().absolute().inset_0().bg(rgba(0x05112832)))
            .child(
                div()
                    .relative()
                    .size_full()
                    .flex()
                    .flex_col()
                    .child(self.title(w, cx))
                    .child(self.tabs(cx))
                    .when(!self.managing, |d| {
                        d.when_some(self.notice(i), |d, (text, color)| {
                            d.child(self.notice_bar(text, color, cx))
                        })
                    })
                    .child(main),
            )
    }
}

#[cfg(test)]
mod registration_guidance_tests {
    use super::*;

    #[test]
    fn only_editable_unregistered_renderers_suggest_registration() {
        let free = registration_notice(State::Free, true).unwrap();
        assert_eq!(free.1, GOLD);
        assert!(free.0.contains("Register for playback"));
        assert!(registration_notice(State::Free, false).is_none());
        assert!(registration_notice(State::Local, true).is_none());
        assert_eq!(registration_notice(State::Missing, false).unwrap().1, MUTED);
        for state in [
            State::Original,
            State::Other,
            State::UnknownVideo,
            State::Error,
        ] {
            let (text, color) = registration_notice(state, false).unwrap();
            assert_ne!(color, GOLD);
            assert!(!text.contains("Register for playback"));
        }
    }

    #[test]
    fn registration_jump_matches_each_card_with_or_without_video_shortcut() {
        for (shortcut, setup) in [(false, false), (true, false), (true, true)] {
            for page in 0..2 {
                let index = registration_index(shortcut, setup, page).unwrap();
                assert_eq!(index, 1 + usize::from(shortcut) + usize::from(setup) + page);
                assert!(
                    settings_rows(shortcut, setup).nth(index) == Some(SettingsRow::Renderer(page))
                );
            }
            assert_eq!(registration_index(shortcut, setup, 2), None);
        }
    }
}
