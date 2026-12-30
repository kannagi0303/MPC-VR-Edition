use crate::{panel::Panel, presets::chip};
use ::gpui::{PathBuilder, canvas, point, prelude::*, relative};

const LEFT: u32 = 0xffd492;
const RIGHT: u32 = 0x70e2f7;
const MUTED: u32 = 0xb3c5d8;
const HEIGHT: f32 = 88.;

// The native model returns 120 equal log intervals through the last tick.
pub fn plot(
    curves: [[f64; 121]; 2],
    mode: usize,
    rate: crate::audio::PlotRate,
    held: bool,
    cx: &Context<Panel>,
) -> impl IntoElement + use<> {
    let limit = rate.limit() as f32;
    let end = format!("{}k", limit / 1000.);
    let mut bar = div().flex().items_center().gap_1();
    for (i, label) in ["EQ", "Off-axis", "After EQ"].into_iter().enumerate() {
        bar = bar.child(
            chip(label.into(), RIGHT, mode == i)
                .id(("response-mode", i))
                .on_click(cx.listener(move |s, _, _, cx| {
                    s.plot_mode = i;
                    cx.notify();
                })),
        );
    }
    let identical = curves[0]
        .iter()
        .zip(&curves[1])
        .all(|(l, r)| (l - r).abs() < 1e-6);
    bar = bar
        .child(div().flex_1())
        .child(
            div()
                .text_color(rgb(LEFT))
                .child(if identical { "L = R" } else { "Left" }),
        );
    if !identical {
        bar = bar.child(div().text_color(rgb(RIGHT)).child("Right"));
    }

    let (top, bottom, interval) = if mode == 0 { (3, 0, 1) } else { (4, -16, 4) };
    let y = move |db: f64| HEIGHT * (top as f32 - db as f32) / (top - bottom) as f32;
    let mut grid = div()
        .relative()
        .mx(px(22.))
        .mt(px(10.))
        .mb(px(21.))
        .h(px(HEIGHT))
        .text_size(px(10.))
        .line_height(px(12.));
    for db in (bottom..=top).step_by(interval) {
        grid = grid.child(
            div()
                .absolute()
                .top(px(y(db as f64)))
                .w_full()
                .h(px(1.))
                .bg(rgba(if db == 0 { 0xb3c5d884 } else { 0xb3c5d82e }))
                .child(
                    div()
                        .absolute()
                        .left(px(-26.))
                        .top(px(-6.))
                        .w(px(22.))
                        .text_right()
                        .child(db.to_string()),
                ),
        );
    }
    for (hz, label) in [
        (20., "20"),
        (50., "50"),
        (100., "100"),
        (200., "200"),
        (500., "500"),
        (1000., "1k"),
        (2000., "2k"),
        (5000., "5k"),
        (10000., "10k"),
        (limit, end.as_str()),
    ] {
        let x = (hz / 20_f32).ln() / (limit / 20.).ln();
        grid = grid.child(
            div()
                .absolute()
                .left(relative(x))
                .h_full()
                .w(px(1.))
                .bg(rgba(0xb3c5d82e))
                .child(
                    div()
                        .absolute()
                        .left(px(-14.))
                        .top(px(HEIGHT + 4.))
                        .w(px(28.))
                        .text_center()
                        .child(label.to_owned()),
                ),
        );
    }
    let lines = canvas(
        |_, _, _| (),
        move |bounds, _, window, _| {
            for (curve, color) in
                curves
                    .iter()
                    .zip([LEFT, RIGHT])
                    .take(if identical { 1 } else { 2 })
            {
                let mut line = PathBuilder::stroke(px(1.6));
                for (i, &db) in curve.iter().enumerate() {
                    let p = bounds.origin + point(bounds.size.width * (i as f32 / 120.), px(y(db)));
                    if i == 0 {
                        line.move_to(p);
                    } else {
                        line.line_to(p);
                    }
                }
                if let Ok(path) = line.build() {
                    window.paint_path(path, rgb(color));
                }
            }
        },
    )
    .size_full();
    div()
        .flex_none()
        .flex()
        .flex_col()
        .rounded(px(6.))
        .bg(rgba(0x0c1929d8))
        .p_2()
        .text_xs()
        .text_color(rgb(MUTED))
        .child(bar)
        .child(
            grid.child(
                div()
                    .absolute()
                    .inset_0()
                    .my(px(-1.))
                    .overflow_hidden()
                    .pt(px(1.))
                    .child(lines),
            ),
        )
        .child(
            div()
                .text_size(px(10.))
                .text_center()
                .when(held, |d| d.text_color(rgb(0xff8278)))
                .child(format!(
                    "Frequency (Hz) · Gain (dB) · {} · {}",
                    rate.caption(),
                    if held {
                        "Last valid layout"
                    } else {
                        "Model estimate"
                    }
                )),
        )
}
