//! Read the local renderer's settings resource without initializing its runtime.
use crate::registration::RENDERERS;
use std::{env, io, os::windows::ffi::OsStrExt, ptr::null_mut, slice};
use windows_sys::Win32::{
    Foundation::{
        ERROR_RESOURCE_DATA_NOT_FOUND, ERROR_RESOURCE_LANG_NOT_FOUND,
        ERROR_RESOURCE_NAME_NOT_FOUND, ERROR_RESOURCE_TYPE_NOT_FOUND, FreeLibrary, GetLastError,
        HMODULE,
    },
    System::LibraryLoader::{
        FindResourceW, LOAD_LIBRARY_AS_DATAFILE, LOAD_LIBRARY_AS_IMAGE_RESOURCE, LoadLibraryExW,
        LoadResource, LockResource, SizeofResource,
    },
};

const CONTROL_SETTINGS: usize = 29501;
const RT_RCDATA: usize = 10;
const MAX_BYTES: usize = 64 * 1024;

struct ResourceModule(HMODULE);
impl Drop for ResourceModule {
    fn drop(&mut self) {
        unsafe { FreeLibrary(self.0) };
    }
}

/// Only existing renderers predating the descriptor use legacy settings.
/// An unreadable module or malformed resource must not trigger that fallback.
pub fn read(page: usize) -> Result<Option<Vec<u8>>, String> {
    let file = RENDERERS.get(page).ok_or("Unknown renderer.")?.file;
    let path = env::current_exe()
        .map_err(|e| e.to_string())?
        .with_file_name(file);
    read_path(page, &path)
}

fn read_path(page: usize, path: &std::path::Path) -> Result<Option<Vec<u8>>, String> {
    let file = RENDERERS[page].file;
    if !path.try_exists().map_err(|e| format!("{file}: {e}"))? {
        return Err(format!("{file} is missing. Refresh in Settings."));
    }
    let wide: Vec<_> = path.as_os_str().encode_wide().chain([0]).collect();
    let handle = unsafe {
        LoadLibraryExW(
            wide.as_ptr(),
            null_mut(),
            LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE,
        )
    };
    if handle.is_null() {
        return Err(format!("{file}: {}", io::Error::last_os_error()));
    }
    let module = ResourceModule(handle);
    let info = unsafe { FindResourceW(module.0, CONTROL_SETTINGS as _, RT_RCDATA as _) };
    if info.is_null() {
        return match unsafe { GetLastError() } {
            ERROR_RESOURCE_TYPE_NOT_FOUND
            | ERROR_RESOURCE_NAME_NOT_FOUND
            | ERROR_RESOURCE_DATA_NOT_FOUND
            | ERROR_RESOURCE_LANG_NOT_FOUND => Ok(None),
            code => Err(format!(
                "{file}: {}",
                io::Error::from_raw_os_error(code as i32)
            )),
        };
    }
    let len = unsafe { SizeofResource(module.0, info) } as usize;
    if !(1..=MAX_BYTES).contains(&len) {
        return Err(format!("{file}: invalid settings resource size."));
    }
    let data = unsafe { LoadResource(module.0, info) };
    if data.is_null() {
        return Err(format!("{file}: {}", io::Error::last_os_error()));
    }
    let bytes = unsafe { LockResource(data) };
    if bytes.is_null() {
        return Err(format!("{file}: cannot access settings resource."));
    }
    // The resource belongs to the mapping, so copy it before ResourceModule drops.
    Ok(Some(
        unsafe { slice::from_raw_parts(bytes.cast::<u8>(), len) }.to_vec(),
    ))
}

#[cfg(test)]
#[test]
fn verify_built_resources_when_requested() {
    let Some(dir) = env::var_os("MPC_CC_VERIFY_DIST") else {
        return;
    };
    for (page, r) in RENDERERS.iter().enumerate() {
        let bytes = read_path(page, &std::path::Path::new(&dir).join(r.file))
            .unwrap()
            .expect("missing RCDATA");
        crate::schema::verify(page, bytes);
    }
}
