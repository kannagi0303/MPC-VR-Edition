use ::gpui::Window;
use std::time::Instant;

// Blend only the two landscapes, never a snapshot of interactive controls.
#[derive(Default)]
pub struct Fade {
    start: Option<Instant>,
    from: f32,
    to: f32,
}
impl Fade {
    fn value(&self) -> f32 {
        let Some(start) = self.start else {
            return self.to;
        };
        let t = (start.elapsed().as_secs_f32() / 0.23).min(1.);
        self.from + (self.to - self.from) * t * t * (3. - 2. * t)
    }
    pub fn select(&mut self, page: usize, reduce: bool) {
        self.from = self.value();
        self.to = page as f32;
        self.start = (!reduce).then(Instant::now);
    }
    pub fn opacity(&mut self, w: &Window) -> f32 {
        let v = self.value();
        if (v - self.to).abs() < 0.001 {
            self.start = None;
            return self.to;
        }
        w.request_animation_frame();
        v
    }
}
