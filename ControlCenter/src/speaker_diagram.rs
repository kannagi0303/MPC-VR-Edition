use ::gpui::{
    Bounds, Div, PathBuilder, Pixels, Point, canvas, fill, point, prelude::*, relative, size,
};

const LEFT: u32 = 0xffcd7d;
const RIGHT: u32 = 0x66dfe9;

fn line(window: &mut Window, points: &[Point<Pixels>], width: f32, color: u32) {
    let mut path = PathBuilder::stroke(px(width));
    path.move_to(points[0]);
    for &p in &points[1..] {
        path.line_to(p);
    }
    if let Ok(path) = path.build() {
        window.paint_path(path, rgba(color));
    }
}

fn length(cm: f64, inches: bool) -> String {
    if inches {
        format!("{:.2} in", cm / crate::number::CM_PER_INCH)
    } else {
        format!("{cm:.1} cm")
    }
}

fn block(w: &mut Window, p: Point<Pixels>, width: f32, height: f32, r: f32, color: u32) {
    let b = Bounds::new(
        p - point(px(width / 2.), px(height / 2.)),
        size(px(width), px(height)),
    );
    w.paint_quad(fill(b, rgba(color)).corner_radii(px(r)));
}

fn listener(w: &mut Window, p: Point<Pixels>) {
    for (y, width, h, tint) in [
        (12., 38., 15., 0x365774ff),
        (11., 32., 12., 0x203952ff),
        (1., 25., 7., 0xe5b593ff),
        (-9., 5., 6., 0xf1c4a2ff),
        (0., 20., 22., 0xf2c6a6ff),
        (2., 20., 19., 0x182334ff),
        (0., 16., 14., 0x30465dff),
        (-3., 11., 4., 0x48627aff),
    ] {
        block(
            w,
            p + point(px(0.), px(y)),
            width,
            h,
            h.min(width) * 0.5,
            tint,
        );
    }
}

fn speaker(w: &mut Window, p: Point<Pixels>, angle: f32, color: u32) {
    let (s, c) = angle.to_radians().sin_cos();
    let at = |x: f32, y: f32| p + point(px(c * x + s * y), px(c * y - s * x));
    line(w, &[p, at(0., 24.)], 1.5, (color << 8) | 0x88);
    for (a, b, width, tint) in [
        (-23., 0., 26., 0x8294a7ff),
        (-22., -1., 24., 0x101c2aff),
        (-20., -5., 21., 0x2a3a4aff),
        (-19., -18., 19., 0x62788bff),
        (-4., -2., 22., 0x070e18ff),
        (-2., 0., 23., (color << 8) | 0xff),
    ] {
        line(w, &[at(0., a), at(0., b)], width, tint);
    }
    for x in [-6., 6.] {
        block(w, at(x, -12.), 4., 4., 2., 0x121f2fff);
    }
}

fn label(x: f32, y: f32, text: String, color: u32) -> impl IntoElement {
    div()
        .absolute()
        .left(relative(x))
        .top(px(y))
        .ml(px(-46.))
        .w(px(92.))
        .flex()
        .justify_center()
        .child(
            div()
                .rounded_md()
                .px_1()
                .bg(rgba(0x091927ef))
                .text_color(rgb(color))
                .child(text),
        )
}

// Keep physical proportions in the normal listening range. Reserve icon
// clearance for very flat triangles and off-centre seats.
fn plan(spacing: f64, offset: f64, front: f64) -> (f32, f32, f32) {
    let half = spacing / 2.;
    let scale = (160. / half.max(offset.abs())).min(100. / front);
    (
        (half * scale / 400.).max(0.14) as f32,
        (offset * scale / 400.) as f32,
        (front * scale).max(76.) as f32,
    )
}

pub fn diagram(g: [f64; 7], distances: [f64; 2], inches: bool, held: bool) -> impl IntoElement {
    let [spacing, offset, forward, lt, rt, la, ra] = g;
    let (span, seat, depth) = plan(spacing, offset, forward);
    let seat_text = if offset.abs() < 0.05 {
        "Centered".into()
    } else {
        format!(
            "{} {}",
            length(offset.abs(), inches),
            if offset < 0. { "left" } else { "right" }
        )
    };
    let row = || div().flex().justify_between();
    let mid = (0.5 + seat / 2.).clamp(0.28, 0.72);
    let gap = (span / 2.).max(0.14);
    div()
        .flex_none()
        .w_full()
        .rounded_md()
        .bg(rgba(0x081421ce))
        .text_xs()
        .text_color(rgb(0xa6b8cc))
        .px_3()
        .py_2()
        .child(
            row()
                .child(div().text_color(rgb(LEFT)).child(format!("L  {la:.1}°")))
                .child(if held {
                    div().text_color(rgb(0xff8278)).child("Last valid layout")
                } else {
                    div().child("Horizontal off-axis")
                })
                .child(div().text_color(rgb(RIGHT)).child(format!("R  {ra:.1}°"))),
        )
        .child(
            div()
                .relative()
                .w_full()
                .h(px(depth + 58.))
                .child(
                    canvas(
                        |_, _, _| (),
                        move |b, _, w, _| {
                            let width = f32::from(b.size.width);
                            let at = |x: f32, y: f32| {
                                b.origin + point(px(width * (0.5 + x)), px(32. + y))
                            };
                            let ear = at(seat, depth);
                            line(w, &[at(-span, 0.), at(span, 0.)], 1., 0x91b2ce88);
                            line(w, &[at(seat, 0.), ear], 1., 0x91b2ce42);
                            for (x, toe, color) in [(-span, lt, LEFT), (span, -rt, RIGHT)] {
                                line(w, &[at(x, 0.), ear], 1.4, (color << 8) | 0xc5);
                                speaker(w, at(x, 0.), toe as f32, color);
                            }
                            listener(w, ear);
                        },
                    )
                    .size_full(),
                )
                .child(label(0.5, 22., length(spacing, inches), 0xdcebf9))
                .child(label(
                    (mid - gap).max(0.13),
                    22. + depth / 2.,
                    length(distances[0], inches),
                    LEFT,
                ))
                .child(label(
                    (mid + gap).min(0.87),
                    22. + depth / 2.,
                    length(distances[1], inches),
                    RIGHT,
                )),
        )
        .child(
            row()
                .child(format!("Front  {}", length(forward, inches)))
                .child(format!("Seat  {seat_text}")),
        )
}

struct Cabinet {
    height: f32,
    width: f32,
    cones: Vec<(f32, f32)>,
}

fn proportions(h: f64, ds: &[f64]) -> Option<Cabinet> {
    if ds.is_empty() || !h.is_finite() || h <= 0. || ds.iter().any(|d| !d.is_finite() || *d <= 0.) {
        return None;
    }
    let max = ds.iter().copied().fold(0., f64::max);
    let total = ds.iter().sum::<f64>();
    let height = h.max(total * 1.12);
    let scale = (146. / height).min(94. / max).min(3.2);
    let gap = (height - total) / (ds.len() + 1) as f64;
    let mut y = gap;
    let cones = ds
        .iter()
        .map(|d| {
            let center = y + d / 2.;
            y += d + gap;
            ((center * scale) as f32, (d * scale) as f32)
        })
        .collect();
    Some(Cabinet {
        height: (height * scale) as f32 + 12.,
        width: (max * scale) as f32 + 16.,
        cones,
    })
}

pub fn cabinet(h: f64, ds: Vec<f64>, inches: bool) -> Div {
    let Some(model) = proportions(h, &ds) else {
        return div().child("Check cabinet and driver sizes.");
    };
    let mut info = div()
        .flex()
        .flex_col()
        .gap_1()
        .child(div().text_color(rgb(RIGHT)).child("Front view · per side"))
        .child(format!("Height  {}", length(h, inches)));
    if ds.len() <= 5 {
        for (i, d) in ds.iter().enumerate() {
            info = info.child(format!("#{}    Ø {}", i + 1, length(*d, inches)));
        }
    } else {
        info = info.child(format!("{} drivers", ds.len()));
    }
    div()
        .w_full()
        .flex_none()
        .flex()
        .items_center()
        .justify_center()
        .gap_4()
        .rounded_md()
        .bg(rgba(0x081421ce))
        .text_xs()
        .text_color(rgb(0xc6d8e9))
        .child(
            canvas(
                |_, _, _| (),
                move |b, _, w, _| {
                    let at = |x: f32, y: f32| {
                        b.origin + point(px(65. + x), px(86. - model.height / 2. + y))
                    };
                    let center = at(0., model.height / 2.);
                    for (inset, tint) in [
                        (0., 0x567084ff),
                        (2., 0x101b26ff),
                        (6., 0x263749ff),
                        (9., 0x1b2837ff),
                    ] {
                        block(
                            w,
                            center,
                            model.width - inset,
                            model.height - inset,
                            3.,
                            tint,
                        );
                    }
                    for &(y, d) in &model.cones {
                        let p = at(0., 6. + y);
                        for (k, tint) in [
                            (1., 0x849baaff),
                            (0.94, 0x060e17ff),
                            (0.83, 0x3e5264ff),
                            (0.72, 0x182332ff),
                            (0.65, 0x293e51ff),
                            (0.49, 0x233345ff),
                            (0.34, 0x090f19ff),
                            (0.26, 0x627e94ff),
                        ] {
                            let diameter = (d * k).max(1.);
                            block(w, p, diameter, diameter, diameter / 2., tint);
                            if d < 5. {
                                break;
                            }
                        }
                        if d > 10. {
                            block(
                                w,
                                p - point(px(d * 0.035), px(d * 0.055)),
                                d * 0.11,
                                d * 0.055,
                                d * 0.025,
                                0xa9d9f3ff,
                            );
                        }
                    }
                    block(w, at(0., model.height - 3.), 7., 1.5, 0.7, 0x66dfe9ff);
                },
            )
            .w(px(130.))
            .h(px(172.)),
        )
        .child(info)
}

#[cfg(test)]
#[test]
fn bounded_geometry() {
    for (h, ds) in [
        (66., vec![4., 11., 24.]),
        (1., vec![150.; 64]),
        (500., vec![0.1]),
        (500., vec![0.1, 150.]),
    ] {
        let m = proportions(h, &ds).unwrap();
        assert_eq!(m.cones.len(), ds.len());
        assert!(m.height <= 159. && m.width <= 111.);
        let mut last = 0.;
        for (y, d) in m.cones {
            assert!(y - d / 2. >= last && y + d / 2. < m.height);
            last = y + d / 2.;
        }
    }
    for (s, x, y) in [(162., 0., 82.), (1., 5000., 1.), (5500., -5000., 4999.)] {
        let (span, seat, depth) = plan(s, x, y);
        assert!(span <= 0.4 && seat.abs() <= 0.4 && depth <= 100.);
    }
    assert!(proportions(66., &[f64::NAN]).is_none());
    assert_eq!(length(2.54, true), "1.00 in");
}
