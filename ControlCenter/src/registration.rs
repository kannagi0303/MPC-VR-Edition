pub mod batch;
use std::{
    ffi::{OsStr, OsString},
    io,
    mem::{size_of, zeroed},
    os::windows::ffi::{OsStrExt, OsStringExt},
    path::{Path, PathBuf},
    ptr::{null, null_mut},
};
use windows_sys::Win32::{
    Foundation::*,
    Storage::FileSystem::*,
    System::{
        Registry::*, SystemInformation::GetSystemDirectoryW, Threading::*,
        Time::FileTimeToSystemTime,
    },
    UI::{Shell::*, WindowsAndMessaging::SW_HIDE},
};

#[derive(Clone, Copy)]
pub struct Renderer {
    pub file: &'static str,
    clsid: &'static str,
}
pub const RENDERERS: [Renderer; 2] = [
    Renderer {
        file: "MPCVRMFG64.ax",
        clsid: "{71F080AA-8661-4093-B15E-4F6903E77D0A}",
    },
    Renderer {
        file: "MPCAR64.ax",
        clsid: "{0A7AD671-4EA4-40C7-B453-338388405CD5}",
    },
];
fn wide(s: impl AsRef<OsStr>) -> Vec<u16> {
    s.as_ref().encode_wide().chain(Some(0)).collect()
}

fn registered(id: &str) -> Result<Option<PathBuf>, u32> {
    let key = wide(format!(r"CLSID\{}\InprocServer32", id));
    let mut buf = vec![0u16; 32768];
    let mut bytes = (buf.len() * 2) as u32;
    let rc = unsafe {
        RegGetValueW(
            HKEY_CLASSES_ROOT,
            key.as_ptr(),
            null(),
            RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_SUBKEY_WOW6464KEY,
            null_mut(),
            buf.as_mut_ptr().cast(),
            &mut bytes,
        )
    };
    match rc {
        ERROR_FILE_NOT_FOUND | ERROR_PATH_NOT_FOUND => Ok(None),
        ERROR_SUCCESS => {
            let len = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
            if len == 0 {
                return Err(ERROR_INVALID_DATA);
            }
            Ok(Some(OsString::from_wide(&buf[..len]).into()))
        }
        _ => Err(rc),
    }
}

// The VR VERSIONINFO identifies the native build. Helper.cpp also embeds
// the Edition release and upstream release together as a UTF-16 literal.
// Read the file as data only; loading the renderer would initialize DLLs.
fn video_release(path: &Path) -> Option<String> {
    if path.metadata().ok()?.len() > 64 * 1024 * 1024 {
        return None;
    }
    let bytes = std::fs::read(path).ok()?;
    let marker = wide("MPC Video Renderer Edition v");
    let prefix: Vec<_> = marker[..marker.len() - 1]
        .iter()
        .flat_map(|v| v.to_le_bytes())
        .collect();
    for (pos, _) in bytes.iter().enumerate().filter(|(_, c)| **c == b'M') {
        if let Some(rest) = bytes[pos..].strip_prefix(prefix.as_slice()) {
            let text = String::from_utf16_lossy(
                &rest
                    .chunks_exact(2)
                    .take(80)
                    .map(|p| u16::from_le_bytes([p[0], p[1]]))
                    .collect::<Vec<_>>(),
            );
            if let Some((release, base)) = text.split_once(" · Based on ") {
                let base = base
                    .trim_start_matches('v')
                    .split(|c: char| !c.is_ascii_digit() && c != '.')
                    .next()?;
                if !base.is_empty()
                    && !release.is_empty()
                    && release.chars().all(|c| c.is_ascii_digit() || c == '.')
                {
                    return Some(format!("v{release}  ·  Base {base}"));
                }
            }
        }
    }
    None
}
fn version(path: &Path) -> Option<String> {
    let name = wide(path);
    unsafe {
        let n = GetFileVersionInfoSizeW(name.as_ptr(), null_mut());
        if n == 0 {
            return None;
        }
        let mut data = vec![0u32; (n as usize).div_ceil(4)];
        if GetFileVersionInfoW(name.as_ptr(), 0, n, data.as_mut_ptr().cast()) == 0 {
            return None;
        }
        let mut ptr = null_mut();
        let mut len = 0;
        if VerQueryValueW(
            data.as_ptr().cast(),
            wide("\\").as_ptr(),
            &mut ptr,
            &mut len,
        ) == 0
            || ptr.is_null()
            || (len as usize) < size_of::<VS_FIXEDFILEINFO>()
        {
            return None;
        }
        let v = ptr.cast::<VS_FIXEDFILEINFO>().read_unaligned();
        let (a, b) = (v.dwFileVersionMS, v.dwFileVersionLS);
        if b & 65535 == 0 {
            return Some(format!("v{}.{}.{}", a >> 16, a & 65535, b >> 16));
        }
        Some(format!(
            "File v{}.{}.{}.{}",
            a >> 16,
            a & 65535,
            b >> 16,
            b & 65535
        ))
    }
}
fn modified(path: &Path) -> String {
    use std::os::windows::fs::MetadataExt;
    if let Ok(m) = path.metadata() {
        let t = m.last_write_time();
        let ft = FILETIME {
            dwLowDateTime: t as u32,
            dwHighDateTime: (t >> 32) as u32,
        };
        let mut st: SYSTEMTIME = unsafe { zeroed() };
        if unsafe { FileTimeToSystemTime(&ft, &mut st) } != 0 {
            return format!(
                "Modified {:04}-{:02}-{:02} UTC",
                st.wYear, st.wMonth, st.wDay
            );
        }
    }
    "No version metadata".into()
}

#[derive(PartialEq, Clone, Copy)]
pub enum State {
    Local,
    Free,
    Other,
    Original,
    UnknownVideo,
    Missing,
    Error,
}
pub struct Status {
    pub state: State,
    pub detail: String,
    pub version: String,
    pub path: PathBuf,
}
impl State {
    pub fn editable(self) -> bool {
        matches!(self, Self::Local | Self::Free)
    }
    pub fn access(self, file: &str) -> Result<(), String> {
        if self.editable() {
            return Ok(());
        }
        Err(match self {
            Self::Missing => {
                format!("Place {file} beside MPCControlCenter.exe, then refresh in Settings.")
            }
            Self::Error => format!("Cannot verify registration for {file}."),
            Self::Original => "The original MPC Video Renderer is registered. See Settings.".into(),
            _ => format!("Another registration conflicts with {file}. See Settings."),
        })
    }
}

fn same_file(path: &Path, other: &Path) -> bool {
    path == other || matches!((path.canonicalize(),other.canonicalize()),(Ok(a),Ok(b)) if a==b)
}

#[cfg(test)]
mod component_tests {
    use super::*;
    use crate::config::{self, Raw};

    #[test]
    fn independent_pages_only_encode_available_renderers() {
        for video in [
            State::Local,
            State::Free,
            State::Missing,
            State::Original,
            State::UnknownVideo,
            State::Other,
            State::Error,
        ] {
            for audio in [
                State::Local,
                State::Free,
                State::Missing,
                State::Other,
                State::Error,
            ] {
                for (page, state) in [video, audio].into_iter().enumerate() {
                    let available = state.access(RENDERERS[page].file).is_ok();
                    assert_eq!(available, matches!(state, State::Free | State::Local));
                    let patch = if available {
                        let fields = crate::schema::bundled(page, false);
                        let raw = Raw::new();
                        let before = if page == 0 {
                            crate::video::decode(&raw, &fields).unwrap()
                        } else {
                            crate::audio::decode(&raw, &fields).unwrap()
                        };
                        let mut after = before.clone();
                        let key = if page == 0 {
                            "EnhancementEnabled"
                        } else {
                            "Cinema"
                        };
                        let index = fields.iter().position(|f| f.key == key).unwrap();
                        after[index] = 1. - before[index];
                        config::patch(page, &raw, &fields, &before, &after).unwrap()
                    } else {
                        Raw::new()
                    };
                    assert_eq!(!patch.is_empty(), available);
                }
            }
        }
    }
}

// Check only file presence and registration ownership on write. Full inspection
// also reads the binary for version information and belongs on the management page.
pub fn check_access(page: usize) -> Result<(), String> {
    let renderer = RENDERERS[page];
    let path = std::env::current_exe()
        .map_err(|e| e.to_string())?
        .with_file_name(renderer.file);
    let state = if !path.is_file() {
        State::Missing
    } else {
        match registered(renderer.clsid) {
            Ok(None) => State::Free,
            Ok(Some(other)) if same_file(&path, &other) => State::Local,
            Ok(Some(_)) => State::Other,
            Err(_) => State::Error,
        }
    };
    state.access(renderer.file)?;
    crate::compat::check(page)
}
// A shared CLSID proves a conflict, not the identity of the other build.
// Inspect local data only. Never invoke an external server for identification.
fn video_conflict(other: &Path) -> State {
    if !matches!(other.components().next(),Some(std::path::Component::Prefix(p)) if matches!(p.kind(),std::path::Prefix::Disk(_)))
        || !other.is_absolute()
    {
        return State::UnknownVideo;
    }
    if video_release(other).is_some() {
        return State::Other;
    }
    let name = other
        .file_name()
        .unwrap_or_default()
        .to_string_lossy()
        .to_ascii_lowercase();
    if matches!(
        name.as_str(),
        "mpcvideorenderer64.ax" | "mpcvideorenderer.ax" | "mpcvr64.ax"
    ) && version(other).is_some()
    {
        State::Original
    } else {
        State::UnknownVideo
    }
}
impl Renderer {
    pub fn inspect(self) -> Status {
        let path = std::env::current_exe()
            .expect("application path")
            .with_file_name(self.file);
        let exists = path.is_file();
        let version = if exists {
            let release = if self.file == "MPCVRMFG64.ax" {
                video_release(&path)
            } else {
                None
            };
            release
                .or_else(|| version(&path))
                .unwrap_or_else(|| modified(&path))
        } else {
            "File missing".into()
        };
        let (state, detail) = match registered(self.clsid) {
            Err(code) => (State::Error, format!("Registry error {code}")),
            Ok(Some(other)) => {
                let same = same_file(&path, &other);
                (
                    if self.file == "MPCVRMFG64.ax" && !same {
                        video_conflict(&other)
                    } else if !exists {
                        State::Missing
                    } else if same {
                        State::Local
                    } else {
                        State::Other
                    },
                    other.display().to_string(),
                )
            }
            Ok(None) => (
                if exists { State::Free } else { State::Missing },
                path.display().to_string(),
            ),
        };
        Status {
            state,
            detail,
            version,
            path,
        }
    }
    pub fn change(self, expected: State) -> Result<String, String> {
        let now = self.inspect();
        if now.state != expected || !expected.editable() {
            return Err("Registration changed. Refresh and try again.".into());
        }
        let remove = expected == State::Local;
        let system = system_directory().map_err(|e| e.to_string())?;
        let mut arg = OsString::from(if remove { "/s /u \"" } else { "/s \"" });
        arg.push(&now.path);
        arg.push("\"");
        let code =
            elevate(&system.join("regsvr32.exe"), &arg, &system, 60000).map_err(elevation_error)?;
        if code != 0 {
            return Err(format!(
                "regsvr32 failed ({code}). Close the player and check dependencies."
            ));
        }
        if self.inspect().state != if remove { State::Free } else { State::Local } {
            return Err("Registration could not be verified. Check the registered path.".into());
        }
        Ok(format!(
            "{} {}. Reopen your player.",
            self.file,
            if remove { "unregistered" } else { "registered" }
        ))
    }
}

fn system_directory() -> io::Result<PathBuf> {
    unsafe {
        let mut dir = [0u16; 512];
        let n = GetSystemDirectoryW(dir.as_mut_ptr(), dir.len() as u32) as usize;
        if n == 0 || n >= dir.len() {
            return Err(io::Error::last_os_error());
        }
        Ok(PathBuf::from(OsString::from_wide(&dir[..n])))
    }
}

fn elevation_error(e: io::Error) -> String {
    if e.raw_os_error() == Some(1223) {
        "Elevation cancelled.".into()
    } else {
        e.to_string()
    }
}

// Only the system registrar or this executable with a fixed operation.
fn elevate(program: &Path, arg: &OsStr, system: &Path, timeout_ms: u32) -> io::Result<u32> {
    unsafe {
        let exe = wide(program);
        let cwd = wide(system);
        let verb = wide("runas");
        let params = wide(arg);
        let mut info: SHELLEXECUTEINFOW = zeroed();
        info.cbSize = size_of::<SHELLEXECUTEINFOW>() as u32;
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        info.lpVerb = verb.as_ptr();
        info.lpFile = exe.as_ptr();
        info.lpParameters = params.as_ptr();
        info.lpDirectory = cwd.as_ptr();
        info.nShow = SW_HIDE;
        if ShellExecuteExW(&mut info) == 0 {
            return Err(io::Error::last_os_error());
        }
        let h = info.hProcess;
        if h.is_null() {
            return Err(io::Error::other("No registrar process"));
        }
        let mut code = 0;
        let result = if WaitForSingleObject(h, timeout_ms) != WAIT_OBJECT_0 {
            Err(io::Error::other(
                "Registration pending. Refresh before retrying.",
            ))
        } else if GetExitCodeProcess(h, &mut code) == 0 {
            Err(io::Error::last_os_error())
        } else {
            Ok(code)
        };
        CloseHandle(h);
        result
    }
}
