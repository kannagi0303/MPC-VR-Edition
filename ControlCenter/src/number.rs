use crate::{
    config::{Field, Kind},
    panel::Panel,
};
use ::gpui::{
    Div, Entity, Focusable, MouseButton,
    component::{
        Sizable,
        input::{Input, InputState},
    },
    prelude::*,
};
use std::{cell::Cell, rc::Rc, time::Duration};

#[derive(Clone, Copy)]
struct Range {
    min: f64,
    max: f64,
    unit: f64,
    step: f64,
}

impl Range {
    fn valid(self, v: f64) -> bool {
        v >= self.min && v <= self.max && (self.unit < 1. || v.fract() == 0.)
    }

    fn advance(self, value: f64, direction: f64, fine: bool) -> f64 {
        let amount = if fine { self.unit } else { self.step };
        (value + direction * amount).clamp(self.min, self.max)
    }
}

fn display(v: f64) -> String {
    format!("{v:.4}")
        .trim_end_matches('0')
        .trim_end_matches('.')
        .to_owned()
}

fn parse(text: &str, initial_text: &str, initial: f64, range: Range) -> f64 {
    // Retain full precision for native geometry even though the editor
    // shows at most four decimals, including after stepping out and back.
    if text == initial_text {
        return initial;
    }
    text.trim()
        .replace(',', ".")
        .parse::<f64>()
        .ok()
        .filter(|&v| range.valid(v))
        .unwrap_or(f64::NAN)
}

pub const CM_PER_INCH: f64 = 2.54;

fn native(text: &str, original: &str, initial: f64, range: Range, factor: f64) -> f64 {
    if factor == 1. || text == original {
        return parse(text, original, initial, range);
    }
    let Ok(v) = text.trim().replace(',', ".").parse::<f64>() else {
        return f64::NAN;
    };
    for edge in [range.min, range.max] {
        if (v - edge / factor).abs() <= 0.00005 {
            return edge;
        }
    }
    let cm = v * factor;
    if range.valid(cm) { cm } else { f64::NAN }
}

#[derive(Clone)]
pub struct Number {
    input: Entity<InputState>,
    percent: bool,
    factor: f64,
    initial: f64,
    initial_text: Rc<str>,
    range: Range,
    hold: Rc<Cell<u64>>,
}

impl Number {
    pub fn new(f: &Field, v: f64, inches: bool, w: &mut Window, cx: &mut Context<Panel>) -> Self {
        let Kind::Number(min, max, unit) = f.kind else {
            unreachable!()
        };
        let step = f.rules.step;
        let factor = if inches && f.label.ends_with("(cm)") {
            CM_PER_INCH
        } else {
            1.
        };
        let text = display(v / factor);
        let initial_text = Rc::from(text.as_str());
        let input = cx.new(|cx| InputState::new(w, cx).default_value(text));
        let slot = f.rules.slot;
        if f.rules.page == 1
            && (crate::speaker_limits::SPACING..=crate::speaker_limits::EAR).contains(&slot)
        {
            // Focus, selection and caret changes must not move the anchor.
            let mut previous = input.read(cx).value();
            cx.observe(&input, move |panel, input, cx| {
                let text = input.read(cx).value();
                if previous != text {
                    previous = text;
                    panel.controls[1].last_measurement = Some(slot);
                }
                cx.notify()
            })
            .detach();
        } else {
            cx.observe(&input, |_, _, cx| cx.notify()).detach();
        }
        Self {
            input,
            factor,
            percent: f.label.contains('%'),
            initial: v,
            initial_text,
            range: Range {
                min,
                max,
                unit,
                step,
            },
            hold: Rc::default(),
        }
    }

    pub fn value(&self, cx: &App) -> f64 {
        native(
            self.input.read(cx).value().as_str(),
            &self.initial_text,
            self.initial,
            self.range,
            self.factor,
        )
    }

    fn step(&self, direction: f64, fine: bool, w: &mut Window, cx: &mut App) -> bool {
        let old = self.value(cx);
        if !old.is_finite() {
            return false;
        }
        let next = if self.factor == 1. {
            self.range.advance(old, direction, fine)
        } else {
            let step = if fine {
                self.range.unit
            } else {
                self.range.step
            };
            (old + direction * step * self.factor).clamp(self.range.min, self.range.max)
        };
        if old == next {
            return false;
        }
        self.input
            .update(cx, |s, cx| s.set_value(display(next / self.factor), w, cx));
        true
    }

    fn button(&self, id: usize, plus: bool, disabled: bool) -> impl IntoElement + use<> {
        let number = self.clone();
        let release = self.hold.clone();
        let outside = self.hold.clone();
        let leave = self.hold.clone();
        let direction = if plus { 1. } else { -1. };
        div()
            .id((if plus { "num-more" } else { "num-less" }, id))
            .w(px(27.))
            .h_full()
            .flex_none()
            .flex()
            .items_center()
            .justify_center()
            .text_size(px(16.))
            .bg(rgba(0xffffff0d))
            .when(disabled, |d| d.opacity(0.32))
            .when(!disabled, |d| {
                d.cursor_pointer().hover(|d| d.bg(rgba(0xffffff28)))
            })
            .child(if plus { "+" } else { "−" })
            .on_mouse_down(MouseButton::Left, move |_, w, cx| {
                if disabled || !number.step(direction, false, w, cx) {
                    return;
                }
                let n = number.clone();
                let token = n.hold.get().wrapping_add(1);
                n.hold.set(token);
                let executor = cx.background_executor().clone();
                w.spawn(cx, async move |cx| {
                    executor.timer(Duration::from_millis(420)).await;
                    // A removed input must never be kept ticking by this task.
                    while n.hold.get() == token && Rc::strong_count(&n.hold) > 1 {
                        if !cx
                            .update(|w, cx| w.is_window_active() && n.step(direction, false, w, cx))
                            .unwrap_or(false)
                        {
                            break;
                        }
                        executor.timer(Duration::from_millis(90)).await;
                    }
                })
                .detach();
            })
            .on_mouse_up(MouseButton::Left, move |_, _, _| {
                release.set(release.get().wrapping_add(1))
            })
            .on_mouse_up_out(MouseButton::Left, move |_, _, _| {
                outside.set(outside.get().wrapping_add(1))
            })
            .on_hover(move |over, _, _| {
                if !*over {
                    leave.set(leave.get().wrapping_add(1))
                }
            })
    }

    pub fn render(&self, id: usize, locked: bool, warning: bool, cx: &Context<Panel>) -> Div {
        if locked {
            self.hold.set(self.hold.get().wrapping_add(1));
        }
        let v = self.value(cx);
        let invalid = !v.is_finite();
        let keyboard = self.clone();
        let wheel = self.clone();
        div()
            .flex()
            .flex_none()
            .items_center()
            .w(px(if self.percent { 116. } else { 138. }))
            .h(px(26.))
            .rounded_md()
            .overflow_hidden()
            .border_1()
            .border_color(rgba(if invalid || warning {
                0xff8278ff
            } else {
                0xffffff38
            }))
            .bg(rgba(0x091422b0))
            .child(self.button(id, false, locked || invalid || v <= self.range.min))
            .child(
                div()
                    .flex_1()
                    .min_w_0()
                    .when(locked, |d| {
                        d.flex().justify_center().child(self.input.read(cx).value())
                    })
                    .when(!locked, |d| {
                        d.child(Input::new(&self.input).small().appearance(false))
                    }),
            )
            .when(self.percent, |d| {
                d.child(div().text_xs().pr_1().text_color(rgb(0xb6c9dd)).child("%"))
            })
            .child(self.button(id, true, locked || invalid || v >= self.range.max))
            .capture_key_down(move |e, w, cx| {
                if locked {
                    return;
                }
                let dir = match e.keystroke.key.as_str() {
                    "up" => 1.,
                    "down" => -1.,
                    _ => return,
                };
                w.prevent_default();
                cx.stop_propagation();
                keyboard.step(dir, true, w, cx);
            })
            .on_scroll(move |e, w, cx| {
                // Scrolling the settings list must not silently edit values.
                if locked || !wheel.input.read(cx).focus_handle(cx).is_focused(w) {
                    return;
                }
                let delta = e.delta.pixel_delta(px(16.)).y;
                if delta == px(0.) {
                    return;
                }
                cx.stop_propagation();
                wheel.step(if delta > px(0.) { 1. } else { -1. }, false, w, cx);
            })
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn steps_bounds_and_calibration_precision() {
        let level = Range {
            min: 0.,
            max: 100.,
            step: 5.,
            unit: 1.,
        };
        assert_eq!(level.advance(60., 1., false), 65.);
        assert_eq!(level.advance(60., -1., true), 59.);
        assert_eq!(level.advance(98., 1., false), 100.);
        assert_eq!(level.advance(2., -1., false), 0.);
        for bad in ["", "-1", "100.1", "3.5", "NaN", "inf"] {
            assert!(parse(bad, "60", 60., level).is_nan());
        }
        let geo = Range {
            min: -90.,
            max: 90.,
            unit: 0.1,
            step: 0.1,
        };
        let angle = 23.12345678;
        assert_eq!(parse(&display(angle), &display(angle), angle, geo), angle);
        assert_eq!(parse("-33,2", &display(angle), angle, geo), -33.2);
        assert_eq!(display(geo.advance(-1.1, 1., false)), "-1");
    }
}
#[cfg(test)]
#[test]
fn inch_conversion() {
    let r = Range {
        min: 0.1,
        max: 10000.,
        step: 0.1,
        unit: 0.1,
    };
    for cm in [0.1, 115.26057435220423, 162., 10000.] {
        let t = display(cm / CM_PER_INCH);
        assert_eq!(native(&t, &t, cm, r, CM_PER_INCH), cm);
    }
    assert_eq!(native("1,5", "1", 2.54, r, CM_PER_INCH), 3.81);
    assert_eq!(native("0.0394", "1", 2.54, r, CM_PER_INCH), 0.1);
    assert!(native("0", "1", 2.54, r, CM_PER_INCH).is_nan());
}
