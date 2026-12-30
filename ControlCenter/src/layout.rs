use crate::{config::Field, panel::Panel};
use ::gpui::{Div, prelude::*};
use raw_window_handle::{HasWindowHandle, RawWindowHandle};
use std::{fs, path::PathBuf};
use windows_sys::Win32::UI::WindowsAndMessaging::*;

pub struct Layout {
    pub pinned: bool,
    pub inches: bool,
    order: [Vec<String>; 2],
    hidden: [std::collections::BTreeSet<String>; 2],
}
fn path() -> Result<PathBuf, String> {
    let base = std::env::var_os("LOCALAPPDATA").ok_or("Local app data unavailable.")?;
    Ok(PathBuf::from(base).join("MPC Edition/Control Center/layout-v1.txt"))
}
const HIDDEN: [&str; 2] = ["@hide-video ", "@hide-audio "];
const PREFIX: [&str; 2] = ["@video ", "@audio "];
impl Layout {
    pub fn load(w: &Window) -> Self {
        let data = path()
            .ok()
            .and_then(|p| fs::read_to_string(p).ok())
            .unwrap_or_default();
        // Keep the original pin marker. Older bare collapsed section names
        // intentionally have no effect on the order of visible sections.
        let pinned = data.lines().any(|s| s == "@pinned") && top(w, true).is_ok();
        Self::from_data(&data, pinned)
    }
    fn from_data(data: &str, pinned: bool) -> Self {
        let migrate = |name: &str| {
            if name == "Research depth" {
                "Depth Estimation".to_owned()
            } else {
                name.to_owned()
            }
        };
        let order = PREFIX.map(|prefix| {
            data.lines()
                .filter_map(|s| s.strip_prefix(prefix).map(migrate))
                .collect()
        });
        let mut hidden: [std::collections::BTreeSet<String>; 2] = HIDDEN.map(|prefix| {
            data.lines()
                .filter_map(|s| s.strip_prefix(prefix).map(migrate))
                .collect()
        });
        if !data.lines().any(|line| line == "@show-video VR Projection") {
            hidden[0].insert("VR Projection".into());
        }
        Self {
            inches: data.lines().any(|s| s == "@inches"),
            pinned,
            order,
            hidden,
        }
    }
    pub fn visible(&self, page: usize, name: &str) -> bool {
        !self.hidden[page].contains(name)
    }
    fn set_visible(&mut self, page: usize, name: &str, on: bool) -> Result<(), String> {
        let old = self.hidden[page].clone();
        if on {
            self.hidden[page].remove(name);
        } else {
            self.hidden[page].insert(name.into());
        }
        if let Err(e) = self.save() {
            self.hidden[page] = old;
            return Err(e);
        }
        Ok(())
    }
    pub fn toggle(&mut self, w: &Window) -> Result<(), String> {
        top(w, !self.pinned)?;
        self.pinned = !self.pinned;
        self.save()
    }
    // Only rearrange display groups. Field indices stay stable for the
    // renderer encoders, linked speaker controls and live preview.
    pub fn groups(&self, page: usize, fields: &[Field]) -> Vec<&'static str> {
        let mut groups = Vec::new();
        for f in fields {
            if !groups.contains(&f.group) {
                groups.push(f.group);
            }
        }
        let saved = &self.order[page];
        groups.sort_by_key(|name| {
            saved
                .iter()
                .position(|s| s.as_str() == *name)
                .unwrap_or(usize::MAX)
        });
        groups
    }
    fn reordered(
        &self,
        page: usize,
        fields: &[Field],
        name: &str,
        target: usize,
    ) -> Option<Vec<String>> {
        let mut groups = self.groups(page, fields);
        let old = groups.iter().position(|g| *g == name)?;
        if target >= groups.len() || old == target {
            return None;
        }
        let moved = groups.remove(old);
        groups.insert(target, moved);
        Some(groups.into_iter().map(str::to_owned).collect())
    }
    fn move_group(
        &mut self,
        page: usize,
        fields: &[Field],
        name: &str,
        target: usize,
    ) -> Result<(), String> {
        let Some(next) = self.reordered(page, fields, name, target) else {
            return Ok(());
        };
        let previous = std::mem::replace(&mut self.order[page], next);
        if let Err(e) = self.save() {
            self.order[page] = previous;
            return Err(e);
        }
        Ok(())
    }
    pub fn save(&self) -> Result<(), String> {
        let file = path()?;
        let mut data = if self.pinned {
            String::from("@pinned\n")
        } else {
            String::new()
        };
        if self.inches {
            data.push_str("@inches\n");
        }
        if self.visible(0, "VR Projection") {
            data.push_str("@show-video VR Projection\n");
        }
        for (prefix, groups) in PREFIX.iter().zip(&self.order) {
            for group in groups {
                data.push_str(prefix);
                data.push_str(group);
                data.push('\n')
            }
        }
        for (prefix, groups) in HIDDEN.iter().zip(&self.hidden) {
            for group in groups {
                data.push_str(prefix);
                data.push_str(group);
                data.push('\n');
            }
        }
        let temp = file.with_extension("txt.tmp");
        fs::create_dir_all(file.parent().unwrap())
            .and_then(|_| fs::write(&temp, data))
            .and_then(|_| fs::rename(&temp, &file))
            .map_err(|e| e.to_string())
    }
}

#[derive(Clone, Copy)]
struct SectionDrag {
    page: usize,
    index: usize,
    name: &'static str,
}
impl Render for SectionDrag {
    fn render(&mut self, _: &mut Window, _: &mut Context<Self>) -> impl IntoElement {
        div()
            .bg(rgba(0x122237ed))
            .rounded_md()
            .px_2()
            .py_1()
            .text_sm()
            .text_color(rgb(0xffffff))
            .child(self.name)
    }
}

impl Panel {
    pub fn order_panel(&self, cx: &Context<Self>) -> Div {
        let mut panel = div().flex().flex_col().flex_none().text_sm().child(
            div()
                .text_xs()
                .text_color(rgb(0xc4d4e5))
                .child("Drag to reorder · Switch to show or hide."),
        );
        for (page, title) in ["Video layout", "Audio layout"].into_iter().enumerate() {
            if self.controls[page].error.is_some() {
                continue;
            }
            let accent = if page == 0 { 0xffd492 } else { 0x94daff };
            panel = panel.child(div().mt_2().mb_1().text_color(rgb(accent)).child(title));
            for (index, name) in self
                .layout
                .groups(page, &self.controls[page].fields)
                .into_iter()
                .enumerate()
            {
                let view = cx.entity().downgrade();
                panel = panel.child(
                    div()
                        .flex()
                        .items_center()
                        .gap_2()
                        .child(
                            div()
                                .flex_1()
                                .id((
                                    if page == 0 {
                                        "video-section"
                                    } else {
                                        "audio-section"
                                    },
                                    index,
                                ))
                                .flex()
                                .items_center()
                                .gap_2()
                                .flex_none()
                                .h(px(25.))
                                .px_2()
                                .cursor_move()
                                .bg(rgba(0x08132094))
                                .hover(|d| d.bg(rgba(0x253955cf)))
                                .child(div().text_color(rgb(accent)).child("⠿"))
                                .child(if name == "Statistics & Diagnostics" {
                                    "Statistics"
                                } else {
                                    name
                                })
                                .on_drag(SectionDrag { page, index, name }, |info, _, _, cx| {
                                    cx.new(|_| *info)
                                })
                                .can_drop(move |any, _, _| {
                                    any.downcast_ref::<SectionDrag>().is_some_and(|drag| {
                                        drag.page == page && drag.index != index
                                    })
                                })
                                .drag_over::<SectionDrag>(move |style, drag, _, _| {
                                    if drag.page != page || drag.index == index {
                                        return style;
                                    }
                                    let style =
                                        style.bg(rgba(0x375373c0)).border_color(rgb(accent));
                                    if drag.index < index {
                                        style.border_b_2()
                                    } else {
                                        style.border_t_2()
                                    }
                                })
                                .on_drop(cx.listener(move |s, drag: &SectionDrag, _, cx| {
                                    if drag.page != page {
                                        return;
                                    }
                                    s.message = match s.layout.move_group(
                                        page,
                                        &s.controls[page].fields,
                                        drag.name,
                                        index,
                                    ) {
                                        Ok(()) => "Section order saved.".into(),
                                        Err(e) => e,
                                    };
                                    cx.notify()
                                })),
                        )
                        .child(
                            Toggle::new(("section-visible", page * 100 + index))
                                .checked(self.layout.visible(page, name))
                                .on_change(move |on, _, cx| {
                                    let _ = view.update(cx, |s, cx| {
                                        s.message = s
                                            .layout
                                            .set_visible(page, name, on)
                                            .err()
                                            .unwrap_or_default();
                                        cx.notify()
                                    });
                                }),
                        ),
                );
            }
        }
        panel
    }
}
fn top(w: &Window, on: bool) -> Result<(), String> {
    let RawWindowHandle::Win32(handle) = HasWindowHandle::window_handle(w)
        .map_err(|e| e.to_string())?
        .as_raw()
    else {
        return Err("Windows handle unavailable".into());
    };
    let order = if on { HWND_TOPMOST } else { HWND_NOTOPMOST };
    if unsafe {
        SetWindowPos(
            handle.hwnd.get() as _,
            order,
            0,
            0,
            0,
            0,
            SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE,
        )
    } == 0
    {
        return Err(std::io::Error::last_os_error().to_string());
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn depth_layout_and_projection_visibility() {
        let l = Layout::from_data("@video Research depth\n@hide-video Research depth", false);
        assert!(!l.visible(0, "VR Projection") && !l.visible(0, "Depth Estimation"));
        assert_eq!(l.order[0], ["Depth Estimation"]);
        assert!(Layout::from_data("@show-video VR Projection", false).visible(0, "VR Projection"));
    }

    #[test]
    fn sections_move_independently_without_changing_fields() {
        let fields = ["A", "B", "A", "C"].map(|group| Field {
            group,
            key: group,
            label: group,
            default: 0.,
            kind: crate::config::Kind::Toggle,
            rules: Default::default(),
        });
        let mut layout = Layout {
            inches: false,
            pinned: true,
            hidden: Default::default(),
            order: [vec!["Unknown".into(), "C".into(), "C".into()], vec![]],
        };
        assert_eq!(layout.groups(0, &fields), ["C", "A", "B"]);
        layout.order[0] = layout.reordered(0, &fields, "C", 2).unwrap();
        assert_eq!(layout.groups(0, &fields), ["A", "B", "C"]);
        layout.order[0] = layout.reordered(0, &fields, "B", 0).unwrap();
        assert_eq!(layout.groups(0, &fields), ["B", "A", "C"]);
        assert_eq!(layout.groups(1, &fields), ["A", "B", "C"]);
        assert!(layout.reordered(0, &fields, "X", 1).is_none());
        assert!(layout.reordered(0, &fields, "C", 3).is_none());
        assert!(layout.reordered(0, &fields, "B", 0).is_none());
        assert_eq!(fields.map(|f| f.group), ["A", "B", "A", "C"]);
    }
}
