//! Session-local preview transport shared with LivePreview.h. A reader may
//! outlive the UI, so the mapping itself cannot identify the active writer.
use std::{
    ptr::null,
    sync::atomic::{AtomicU32, Ordering::SeqCst},
};
use windows_sys::Win32::{
    Foundation::{
        CloseHandle, ERROR_ALREADY_EXISTS, GetLastError, HANDLE, INVALID_HANDLE_VALUE, SetLastError,
    },
    System::{
        Memory::{
            CreateFileMappingW, FILE_MAP_WRITE, MEMORY_MAPPED_VIEW_ADDRESS, MapViewOfFile,
            PAGE_READWRITE, UnmapViewOfFile,
        },
        SystemInformation::GetTickCount,
        Threading::CreateMutexW,
    },
};

const NAME: &str = r"Local\MPCEdition.Live.v1";
const MAGIC: u32 = 0x4D504301;
#[repr(C)]
struct Record {
    sequence: AtomicU32,
    tick: AtomicU32,
    mode: AtomicU32,
    values: [AtomicU32; 10],
    magic: AtomicU32,
}
// Video, audio, and the most recent video commit. A rapid drag after Apply
// can replace a preview before the renderer has consumed the commit.
type Pages = [Record; 3];
const _: () = assert!(size_of::<Pages>() == 168);

struct Handle(HANDLE);
impl Drop for Handle {
    fn drop(&mut self) {
        unsafe {
            CloseHandle(self.0);
        }
    }
}

pub struct Publisher {
    view: MEMORY_MAPPED_VIEW_ADDRESS,
    active: [bool; 2],
    pub control: crate::control_live::ControlLive,
    _mapping: Handle,
    // Dropped last, after publishing any cancellation and unmapping.
    _writer: Handle,
}

impl Publisher {
    pub fn new(available: [bool; 2]) -> Result<Self, String> {
        if !available.contains(&true) {
            return Err("No local renderer available.".into());
        }
        let writer_name: Vec<_> = format!("{NAME}.Writer").encode_utf16().chain([0]).collect();
        let name: Vec<_> = NAME.encode_utf16().chain([0]).collect();
        // Creation is exclusive by name. No mutex waits on either side.
        let writer = unsafe {
            SetLastError(0);
            CreateMutexW(null(), 0, writer_name.as_ptr())
        };
        if writer.is_null() {
            return Err(std::io::Error::last_os_error().to_string());
        }
        let writer = Handle(writer);
        if unsafe { GetLastError() } == ERROR_ALREADY_EXISTS {
            return Err("Another Control Center owns live preview.".into());
        }
        let bytes = size_of::<Pages>();
        let mapping = unsafe {
            CreateFileMappingW(
                INVALID_HANDLE_VALUE,
                null(),
                PAGE_READWRITE,
                0,
                bytes as u32,
                name.as_ptr(),
            )
        };
        if mapping.is_null() {
            return Err(std::io::Error::last_os_error().to_string());
        }
        let mapping = Handle(mapping);
        let view = unsafe { MapViewOfFile(mapping.0, FILE_MAP_WRITE, 0, 0, bytes) };
        if view.Value.is_null() {
            return Err(std::io::Error::last_os_error().to_string());
        }
        let mut publisher = Self {
            view,
            active: [false; 2],
            control: match crate::control_live::ControlLive::open(available) {
                Ok(control) => control,
                Err(e) => {
                    unsafe { UnmapViewOfFile(view) };
                    return Err(e);
                }
            },
            _mapping: mapping,
            _writer: writer,
        };
        for (page, enabled) in available.into_iter().enumerate() {
            if !enabled {
                continue;
            }
            let old = publisher.record(page);
            if old.sequence.load(SeqCst) & 1 != 0 || old.mode.load(SeqCst) == 1 {
                publisher.send(page, 0, [0; 10]);
            }
        }
        Ok(publisher)
    }
    fn record(&self, page: usize) -> &Record {
        // MapViewOfFile guarantees page alignment. All fields are atomic
        // integers, valid for any initial bytes. The view lives until Drop.
        let pages = unsafe { &*self.view.Value.cast::<Pages>() };
        &pages[page]
    }
    pub fn send(&mut self, page: usize, mode: u32, values: [u32; 10]) {
        self.write(page, mode, values);
        self.active[page] = mode == 1;
    }
    fn write(&self, page: usize, mode: u32, values: [u32; 10]) {
        let r = self.record(page);
        let odd = r.sequence.load(SeqCst) | 1;
        r.sequence.store(odd, SeqCst);
        if page == 0 && mode == 2 {
            // Keep the previous preview unreadable while publishing Apply.
            self.write(2, mode, values);
        }
        r.tick.store(unsafe { GetTickCount() }, SeqCst);
        r.mode.store(mode, SeqCst);
        for (dst, src) in r.values.iter().zip(values) {
            dst.store(src, SeqCst);
        }
        r.magic.store(MAGIC, SeqCst);
        r.sequence.store(odd.wrapping_add(1).max(2), SeqCst);
    }
    pub fn heartbeat(&mut self) -> bool {
        // Restore the complete snapshot first. The legacy reader forgets
        // its sequence on expiry and can resume with a tick update alone.
        let redraw = self.control.heartbeat();
        for page in 0..2 {
            if self.active[page] {
                self.record(page)
                    .tick
                    .store(unsafe { GetTickCount() }, SeqCst);
            }
        }
        redraw
    }
}

impl Drop for Publisher {
    fn drop(&mut self) {
        for page in 0..2 {
            if self.active[page] {
                self.send(page, 0, [0; 10]);
            }
        }
        unsafe {
            UnmapViewOfFile(self.view);
        }
    }
}
