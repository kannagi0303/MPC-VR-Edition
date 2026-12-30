//! First-run registration. The elevated process never opens Vitra, loads
//! user settings, or accepts a path or command from the caller.
use super::{RENDERERS, State, elevate, elevation_error, registered, system_directory};
use std::{env, ffi::OsStr, os::windows::process::CommandExt, path::PathBuf, process};
use windows_sys::Win32::System::Threading::CREATE_NO_WINDOW;

const REGISTER_BOTH: &str = "--register-both";
const BLOCKED: i32 = 4;

pub fn available(states: [State; 2], usable: [bool; 2]) -> bool {
    states == [State::Free; 2] && usable == [true; 2]
}

fn free_path(i: usize) -> Option<PathBuf> {
    let r = RENDERERS[i];
    let path = env::current_exe().ok()?.with_file_name(r.file);
    if !path.is_file() || registered(r.clsid).ok()?.is_some() {
        return None;
    }
    crate::compat::check(i).ok()?;
    crate::schema::load(i, false).ok()?;
    Some(path)
}

fn run_pair(
    mut ready: impl FnMut(usize) -> Option<PathBuf>,
    mut register: impl FnMut(PathBuf) -> bool,
) -> i32 {
    // Check both before starting and recheck ownership before each call.
    if (0..2).any(|i| ready(i).is_none()) {
        return BLOCKED;
    }
    let mut failures = 0;
    for i in 0..2 {
        if !ready(i).is_some_and(&mut register) {
            failures |= 1 << i;
        }
    }
    failures
}

pub fn run_if_requested() {
    let mut args = env::args_os().skip(1);
    if args.next().as_deref() != Some(OsStr::new(REGISTER_BOTH)) {
        return;
    }
    if args.next().is_some() || unsafe { windows_sys::Win32::UI::Shell::IsUserAnAdmin() } == 0 {
        process::exit(BLOCKED);
    }
    let Ok(dir) = system_directory() else {
        process::exit(BLOCKED)
    };
    let registrar = dir.join("regsvr32.exe");
    let code = run_pair(free_path, |path| {
        process::Command::new(&registrar)
            .current_dir(&dir)
            .creation_flags(CREATE_NO_WINDOW)
            .arg("/s")
            .arg(path)
            .status()
            .is_ok_and(|exit| exit.success())
    });
    process::exit(code)
}

fn report(code: u32, states: [State; 2]) -> Result<String, String> {
    if code == BLOCKED as u32 {
        return Err("Registration changed. Refresh and try again.".into());
    }
    match states.map(|s| s == State::Local) {
        [true, true] if code == 0 => Ok("Both renderers registered. Reopen your player.".into()),
        [true, false] => Err("Video registered. Check Audio in Settings.".into()),
        [false, true] => Err("Audio registered. Check Video in Settings.".into()),
        _ => Err("Could not verify both renderers. Check Settings.".into()),
    }
}

fn dispatch<T>(
    selected: [bool; 2],
    single: impl FnOnce(usize) -> Result<T, String>,
    both: impl FnOnce() -> Result<T, String>,
) -> Result<T, String> {
    match selected {
        [false, false] => Err("Select a renderer.".into()),
        [true, false] => single(0),
        [false, true] => single(1),
        [true, true] => both(),
    }
}

pub fn register(selected: [bool; 2]) -> Result<String, String> {
    dispatch(
        selected,
        |i| RENDERERS[i].change(State::Free),
        register_both,
    )
}

fn register_both() -> Result<String, String> {
    if (0..2).any(|i| free_path(i).is_none()) {
        return Err("Registration changed. Refresh and try again.".into());
    }
    let exe = env::current_exe().map_err(elevation_error)?;
    let dir = system_directory().map_err(elevation_error)?;
    let code = elevate(&exe, OsStr::new(REGISTER_BOTH), &dir, 120000).map_err(elevation_error)?;
    report(code, RENDERERS.map(|r| r.inspect().state))
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn first_run_requires_two_free_usable_renderers() {
        assert!(available([State::Free; 2], [true; 2]));
        for i in 0..2 {
            let mut usable = [true; 2];
            usable[i] = false;
            assert!(!available([State::Free; 2], usable));
            for state in [
                State::Original,
                State::Other,
                State::Missing,
                State::UnknownVideo,
                State::Error,
                State::Local,
            ] {
                let mut states = [State::Free; 2];
                states[i] = state;
                assert!(!available(states, [true; 2]));
            }
        }
        let simulate = |selection| dispatch(selection, Ok, || Ok(2));
        assert!(simulate([false; 2]).is_err());
        assert_eq!(simulate([true, false]), Ok(0));
        assert_eq!(simulate([false, true]), Ok(1));
        assert_eq!(simulate([true; 2]), Ok(2));
        assert_eq!(
            elevation_error(std::io::Error::from_raw_os_error(1223)),
            "Elevation cancelled."
        );
    }

    #[test]
    fn conflict_before_or_during_registration_never_overwrites() {
        let mut calls = Vec::new();
        let path = |i: usize| PathBuf::from(RENDERERS[i].file);
        assert_eq!(
            run_pair(|i| (i == 0).then(|| path(i)), |_| panic!()),
            BLOCKED
        );
        let mut checked = [false; 2];
        let mask = run_pair(
            |i| {
                if i == 1 && checked[i] {
                    return None;
                }
                checked[i] = true;
                Some(path(i))
            },
            |p| {
                calls.push(p);
                true
            },
        );
        assert_eq!(mask, 2);
        assert_eq!(calls, [path(0)]);
    }

    #[test]
    fn keep_verified_success_and_report_partial_failure() {
        for fail in 0..4 {
            let mut calls = 0;
            let result = run_pair(
                |i| Some(PathBuf::from(RENDERERS[i].file)),
                |_| {
                    let ok = fail & (1 << calls) == 0;
                    calls += 1;
                    ok
                },
            );
            assert_eq!(calls, 2);
            assert_eq!(result, fail);
            let states = [1, 2].map(|bit| {
                if fail & bit == 0 {
                    State::Local
                } else {
                    State::Free
                }
            });
            assert_eq!(report(result as u32, states).is_ok(), fail == 0);
        }
        assert!(report(0, [State::Local, State::Other]).is_err());
    }
}
