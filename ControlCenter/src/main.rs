#![windows_subsystem = "windows"]
extern crate gpui_vitra as gpui;
mod audio;
mod audio_sync;
mod compat;
mod config;
mod control_live;
mod layout;
mod live;
mod number;
mod panel;
mod presets;
mod registration;
mod resource;
mod schema;
mod settings;
mod shortcut;
mod speaker_diagram;
mod speaker_limits;
mod speaker_plot;
mod statistics;
mod status;
mod transition;
mod video;
use ::gpui::{
    Bounds, WindowBounds, WindowOptions,
    component::{Root, ThemeMode},
    prelude::*,
    size,
};
fn main() -> Result<(), String> {
    registration::batch::run_if_requested();
    Vitra::run(|cx| {
        VitraTheme::current(cx).apply_with(ThemeMode::Dark, Palette::current(cx), cx);
        let dim = size(px(460.), px(480.));
        let bounds = Bounds::centered(None, dim, cx);
        cx.on_window_closed(|cx, _| {
            if cx.windows().is_empty() {
                cx.quit()
            }
        })
        .detach();
        let open = cx.open_window(
            WindowOptions {
                window_bounds: Some(WindowBounds::Windowed(bounds)),
                window_min_size: Some(size(px(380.), px(300.))),
                titlebar: Some(::gpui::TitlebarOptions {
                    appears_transparent: true,
                    ..Default::default()
                }),
                ..Default::default()
            },
            |w, cx| {
                w.set_window_title("MPC Control Center");
                use raw_window_handle::{HasWindowHandle, RawWindowHandle};
                if let Ok(handle) = w.window_handle() {
                    if let RawWindowHandle::Win32(win) = handle.as_raw() {
                        unsafe {
                            windows_sys::Win32::UI::WindowsAndMessaging::SetPropW(
                                win.hwnd.get() as _,
                                windows_sys::w!("MPCEdition.ControlCenter.v1"),
                                1usize as _,
                            );
                        }
                    }
                }
                let view = cx.new(|cx| panel::Panel::new(w, cx));
                let weak = view.downgrade();
                w.on_window_should_close(cx, move |_, cx| {
                    let _ = weak.update(cx, |s, _| s.cancel_live());
                    true
                });
                cx.new(|cx| Root::new(view, w, cx))
            },
        );
        cx.spawn(async move |cx| {
            if open.await.is_err() {
                cx.update(|cx| cx.quit())
            } else {
                cx.update(|cx| cx.activate(true))
            }
        })
        .detach();
    })
}
