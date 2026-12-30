//! CC preference, deliberately separate from the renderer and its presets.
use crate::{
    config::{self, Raw},
    panel::Panel,
    presets::chip,
};
use ::gpui::{Div, FocusHandle, prelude::*};

pub const PATH: &str = r"Software\MPC Edition\Control Center";
pub const PAGE: usize = 2;
const NAME: &str = "Shortcut";
const DEFAULT: u32 = b'C' as u32;

fn encode(key: &str, ctrl: bool, shift: bool, alt: bool) -> Option<u32> {
    let key = key.to_ascii_uppercase();
    let vk = if key.len() == 1 && key.as_bytes()[0].is_ascii_alphanumeric() {
        key.as_bytes()[0] as u32
    } else {
        let n = key.strip_prefix('F')?.parse::<u32>().ok()?;
        if !(1..=11).contains(&n) || n == 10 || (alt && n == 4) {
            return None;
        }
        0x6f + n
    };
    Some(vk | ((ctrl as u32) << 8) | ((shift as u32) << 9) | ((alt as u32) << 10))
}

fn label(code: u32) -> String {
    if code == 0 {
        return "Disabled".into();
    }
    let mut s = String::new();
    if code & 256 != 0 {
        s.push_str("Ctrl+")
    }
    if code & 512 != 0 {
        s.push_str("Shift+")
    }
    if code & 1024 != 0 {
        s.push_str("Alt+")
    }
    match code & 255 {
        vk @ (48..=57 | 65..=90) => s.push(vk as u8 as char),
        vk @ 112..=122 if vk != 121 => s.push_str(&format!("F{}", vk - 111)),
        _ => return "Unsupported".into(),
    }
    s
}

pub struct Shortcut {
    pub raw: Raw,
    saved: u32,
    value: u32,
    focus: FocusHandle,
    error: Option<String>,
}
impl Shortcut {
    pub fn load(cx: &mut Context<Panel>) -> Self {
        let (raw, mut error) = match config::load(PAGE) {
            Ok(r) => (r, None),
            Err(e) => (Raw::new(), Some(e)),
        };
        let saved = match raw.get(NAME) {
            None => DEFAULT,
            Some((4, b)) if b.len() == 4 => u32::from_le_bytes(b.as_slice().try_into().unwrap()),
            _ => {
                error = Some("Unknown shortcut format.".into());
                0
            }
        };
        Self {
            raw,
            saved,
            value: saved,
            focus: cx.focus_handle(),
            error,
        }
    }
    pub fn dirty(&self) -> bool {
        self.saved != self.value
    }
    pub fn patch(&self) -> Raw {
        let mut patch = Raw::new();
        if self.dirty() {
            patch.insert(NAME.into(), (4, self.value.to_le_bytes().to_vec()));
        }
        patch
    }
    pub fn committed(&mut self, patch: Raw) {
        self.raw.extend(patch);
        self.saved = self.value;
    }
}

impl Panel {
    pub fn shortcut_row(&self, w: &Window, cx: &Context<Self>) -> Div {
        let capturing = self.shortcut.focus.is_focused(w);
        let mut section = div().flex().flex_col().gap_1().text_xs();
        if let Some(error) = &self.shortcut.error {
            return section.child(format!("Player shortcut · {error}"));
        }
        let key = if capturing {
            "Press a key…".into()
        } else {
            label(self.shortcut.value)
        };
        let mut line = div()
            .flex()
            .items_center()
            .gap_1()
            .flex_wrap()
            .child(div().flex_1().child("Open Control Center"))
            .child(
                chip(key, self.accent(), capturing)
                    .min_w(px(62.))
                    .id("shortcut-key")
                    .track_focus(&self.shortcut.focus)
                    .on_click(cx.listener(|s, _, w, cx| {
                        s.shortcut.focus.focus(w, cx);
                        cx.notify()
                    }))
                    .capture_key_down(cx.listener(|s, e: &::gpui::KeyDownEvent, w, cx| {
                        cx.stop_propagation();
                        w.prevent_default();
                        let k = &e.keystroke;
                        if k.key != "escape" {
                            let m = k.modifiers;
                            let Some(code) =
                                encode(&k.key, m.control, m.shift, m.alt).filter(|_| !m.platform)
                            else {
                                s.message =
                                    "Use A–Z, 0–9, F1–F9 or F11. Alt+F4 is reserved.".into();
                                cx.notify();
                                return;
                            };
                            s.shortcut.value = code;
                        }
                        s.message.clear();
                        w.blur(cx);
                        cx.notify()
                    })),
            );
        for (title, value) in [("Default", DEFAULT), ("Disable", 0)] {
            line = line.child(chip(title.into(), self.accent(), false).id(title).on_click(
                cx.listener(move |s, _, w, cx| {
                    s.shortcut.value = value;
                    s.message.clear();
                    w.blur(cx);
                    cx.notify()
                }),
            ));
        }
        section = section.child(line);
        section.child(div().text_color(::gpui::rgb(0xa6b8cc)).child(if capturing {
            "Ctrl, Shift and Alt are optional. Esc cancels."
        } else {
            "Video player only. Click the key to change it."
        }))
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn shortcut_wire_format() {
        assert_eq!(encode("c", false, false, false), Some(DEFAULT));
        assert_eq!(encode("c", true, true, false), Some(0x343));
        assert_eq!(encode("f9", false, false, true), Some(0x478));
        assert_eq!(label(0x478), "Alt+F9");
        assert_eq!(label(0), "Disabled");
        assert_eq!(encode("f4", false, false, true), None);
        for code in [0x43, 0x39, 0x70, 0x77, 0x7a] {
            for modifiers in 0..8 {
                let key = label(code);
                assert_eq!(
                    encode(
                        &key,
                        modifiers & 1 != 0,
                        modifiers & 2 != 0,
                        modifiers & 4 != 0
                    ),
                    Some(code | (modifiers << 8))
                );
            }
        }
        for k in ["escape", "f10", "f12", "space", "enter", "tab", "left"] {
            assert_eq!(encode(k, false, false, false), None);
        }
    }
}
