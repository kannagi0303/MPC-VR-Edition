use std::{
    collections::BTreeMap,
    ptr::{null, null_mut},
};
use windows_sys::Win32::{
    Foundation::*,
    Storage::FileSystem::{CommitTransaction, CreateTransaction},
    System::Registry::*,
};
pub type Raw = BTreeMap<String, (u32, Vec<u8>)>;
#[derive(Clone, Copy, Debug)]
pub enum Kind {
    Toggle,
    Choice(&'static [(i32, &'static str)]),
    Number(f64, f64, f64),
}
#[derive(Clone, Copy, Debug)]
pub struct Field {
    pub key: &'static str,
    pub group: &'static str,
    pub label: &'static str,
    pub default: f64,
    pub kind: Kind,
    pub rules: Rules,
}

#[derive(Clone, Copy, Debug, Default)]
pub struct Rules {
    pub page: usize,
    pub slot: usize,
    pub requires: &'static str,
    pub preset: bool,
    pub hidden: bool,
    pub depth: bool,
    pub step: f64,
}

pub fn merge(raw: &mut Raw, patch: Raw) {
    for (key, value) in patch {
        if let Some((_, old)) = raw.iter_mut().find(|(k, _)| k.eq_ignore_ascii_case(&key)) {
            *old = value;
        } else {
            raw.insert(key, value);
        }
    }
}
struct Key(HKEY);
impl Drop for Key {
    fn drop(&mut self) {
        unsafe {
            RegCloseKey(self.0);
        }
    }
}
struct Tx(HANDLE);
impl Drop for Tx {
    fn drop(&mut self) {
        unsafe {
            CloseHandle(self.0);
        }
    }
}
fn check(rc: u32) -> Result<(), String> {
    if rc == 0 {
        Ok(())
    } else {
        Err(format!("Registry error {rc}. Reload settings."))
    }
}
fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(Some(0)).collect()
}
fn path(page: usize) -> Vec<u16> {
    wide(match page {
        0 => crate::video::KEY,
        1 => crate::audio::KEY,
        crate::shortcut::PAGE => crate::shortcut::PATH,
        _ => unreachable!(),
    })
}
fn values(key: &Key) -> Result<Raw, String> {
    let mut out = Raw::new();
    let mut name = vec![0u16; 16384];
    let mut data = vec![0u8; 65536];
    for i in 0..4096 {
        let (mut n, mut size, mut ty) = (name.len() as u32, data.len() as u32, 0);
        let rc = unsafe {
            RegEnumValueW(
                key.0,
                i,
                name.as_mut_ptr(),
                &mut n,
                null_mut(),
                &mut ty,
                data.as_mut_ptr(),
                &mut size,
            )
        };
        if rc == ERROR_NO_MORE_ITEMS {
            return Ok(out);
        }
        check(rc)?;
        let k = String::from_utf16(&name[..n as usize]).map_err(|_| "Invalid registry name")?;
        out.insert(k, (ty, data[..size as usize].to_vec()));
    }
    Err("Unexpected settings layout".into())
}
pub fn snapshot(page: usize, fields: &[Field]) -> Result<(Raw, Vec<f64>), String> {
    let raw = load(page)?;
    let values = match page {
        0 => crate::video::decode(&raw, fields)?,
        1 => crate::audio::decode(&raw, fields)?,
        _ => return Err("Unknown renderer.".into()),
    };
    Ok((raw, values))
}

pub fn patch(
    page: usize,
    raw: &Raw,
    fields: &[Field],
    before: &[f64],
    after: &[f64],
) -> Result<Raw, String> {
    match page {
        0 => crate::video::encode(raw, fields, before, after),
        1 => crate::audio::encode(raw, fields, before, after),
        _ => Err("Unknown renderer.".into()),
    }
}

// Only CC polls this stamp. Never enumerate settings from a render callback in VR.
pub fn write_stamp(page: usize) -> Option<u64> {
    let mut h = null_mut();
    let rc = unsafe {
        RegOpenKeyExW(
            HKEY_CURRENT_USER,
            path(page).as_ptr(),
            0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY,
            &mut h,
        )
    };
    if rc == ERROR_FILE_NOT_FOUND {
        return Some(0);
    }
    if rc != ERROR_SUCCESS {
        return None;
    }
    let key = Key(h);
    let mut time = FILETIME::default();
    let rc = unsafe {
        RegQueryInfoKeyW(
            key.0,
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
            null_mut(),
            &mut time,
        )
    };
    (rc == ERROR_SUCCESS)
        .then_some((u64::from(time.dwHighDateTime) << 32) | u64::from(time.dwLowDateTime))
}

pub fn load(page: usize) -> Result<Raw, String> {
    let mut h = null_mut();
    let rc = unsafe {
        RegOpenKeyExW(
            HKEY_CURRENT_USER,
            path(page).as_ptr(),
            0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY,
            &mut h,
        )
    };
    if matches!(rc, ERROR_FILE_NOT_FOUND | ERROR_PATH_NOT_FOUND) {
        return Ok(Raw::new());
    }
    check(rc)?;
    values(&Key(h))
}
// No partial calibration updates: check the snapshot and publish all changed keys
// in a single transaction. Closing an uncommitted transaction rolls it back.
pub fn save(page: usize, baseline: &Raw, patch: &Raw) -> Result<(), String> {
    save_all(&[(page, baseline, patch)])
}
// Validate and commit both tabs as one transaction; neither tab can be saved alone on error.
pub fn save_all(edits: &[(usize, &Raw, &Raw)]) -> Result<(), String> {
    if edits.iter().all(|(_, _, patch)| patch.is_empty()) {
        return Ok(());
    }
    let handle = unsafe { CreateTransaction(null_mut(), null_mut(), 0, 0, 0, 0, null()) };
    if handle == INVALID_HANDLE_VALUE || handle.is_null() {
        return Err("Cannot start settings transaction.".into());
    }
    let tx = Tx(handle);
    for &(page, baseline, patch) in edits {
        if patch.is_empty() {
            continue;
        }
        let mut h = null_mut();
        check(unsafe {
            RegCreateKeyTransactedW(
                HKEY_CURRENT_USER,
                path(page).as_ptr(),
                0,
                null(),
                0,
                KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY,
                null(),
                &mut h,
                null_mut(),
                tx.0,
                null(),
            )
        })?;
        let key = Key(h);
        if values(&key)? != *baseline {
            return Err("Settings changed outside Control Center. Reopen Control Center.".into());
        }
        for (k, (ty, b)) in patch
            .iter()
            .filter(|(k, _)| k.as_str() != "SettingsRevision")
            .chain(patch.get_key_value("SettingsRevision"))
        {
            check(unsafe {
                RegSetValueExW(key.0, wide(k).as_ptr(), 0, *ty, b.as_ptr(), b.len() as u32)
            })?;
        }
        drop(key);
    }
    if unsafe { CommitTransaction(tx.0) } == 0 {
        return Err(format!(
            "Settings not committed: {}",
            std::io::Error::last_os_error()
        ));
    }
    Ok(())
}
