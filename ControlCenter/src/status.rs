//! Read-only renderer telemetry. The command mailbox and its ACKs remain independent.
use std::sync::atomic::{AtomicU8, AtomicU32, Ordering::SeqCst};
use windows_sys::Win32::{
    Foundation::CloseHandle,
    System::{
        Memory::{
            FILE_MAP_READ, MEMORY_MAPPED_VIEW_ADDRESS, MapViewOfFile, OpenFileMappingW,
            UnmapViewOfFile,
        },
        SystemInformation::GetTickCount,
    },
};

const MAGIC: u32 = 0x4d505301;
const TTL_MS: u32 = 2500;

#[cfg(test)]
#[repr(u8)]
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum State {
    Unknown = 0,
    Preparing,
    Active,
    Inapplicable,
    Off,
    Failed,
    Deferred,
    Idle,
}

#[cfg(test)]
impl From<u8> for State {
    fn from(value: u8) -> Self {
        match value {
            1 => Self::Preparing,
            2 => Self::Active,
            3 => Self::Inapplicable,
            4 => Self::Off,
            5 => Self::Failed,
            6 => Self::Deferred,
            7 => Self::Idle,
            _ => Self::Unknown,
        }
    }
}

// ControlStatus.h: one independently published record for each renderer.
#[repr(C)]
struct Record {
    sequence: AtomicU32,
    magic: AtomicU32,
    tick: AtomicU32,
    owner: AtomicU32,
    values: [AtomicU8; 96],
}
const _: () = assert!(size_of::<Record>() == 112 && std::mem::offset_of!(Record, values) == 16);

enum Report<T> {
    Missing,
    Publishing,
    Ready(u32, T),
}

impl Record {
    // No retries while a writer is updating. Only a coherent snapshot can
    // advance the previous report's expiration time.
    fn read<T>(&self, decode: impl FnOnce(&[AtomicU8; 96]) -> T) -> Report<T> {
        let seq = self.sequence.load(SeqCst);
        if seq == 0 {
            return Report::Missing;
        }
        if seq & 1 != 0 {
            return Report::Publishing;
        }
        let magic = self.magic.load(SeqCst);
        let tick = self.tick.load(SeqCst);
        let data = decode(&self.values);
        if self.sequence.load(SeqCst) != seq {
            Report::Publishing
        } else if magic != MAGIC {
            Report::Missing
        } else {
            Report::Ready(tick, data)
        }
    }
}

struct View(
    MEMORY_MAPPED_VIEW_ADDRESS,
    windows_sys::Win32::Foundation::HANDLE,
);

impl View {
    fn open() -> Option<Self> {
        let name = windows_sys::core::w!("Local\\MPCEdition.Status.v1");
        let handle = unsafe { OpenFileMappingW(FILE_MAP_READ, 0, name) };
        if handle.is_null() {
            return None;
        }
        let view = unsafe { MapViewOfFile(handle, FILE_MAP_READ, 0, 0, size_of::<[Record; 2]>()) };
        if view.Value.is_null() {
            unsafe { CloseHandle(handle) };
            return None;
        }
        Some(Self(view, handle))
    }

    fn records(&self) -> &[Record; 2] {
        // Offset zero is page aligned and the checked view covers both records.
        unsafe { &*self.0.Value.cast::<[Record; 2]>() }
    }
}

impl Drop for View {
    fn drop(&mut self) {
        unsafe {
            UnmapViewOfFile(self.0);
            CloseHandle(self.1);
        }
    }
}

#[derive(Default)]
pub struct AudioRate {
    tick: u32,
    hz: Option<u32>,
    link: Option<(u32, u32)>,
}

fn connected(owner: u32, token: u32) -> bool {
    let name: Vec<u16> = format!(r"Local\MPCEdition.AudioLink.v1.{owner}.{token}")
        .encode_utf16()
        .chain([0])
        .collect();
    // Close immediately. Holding this handle between polls would mask a crash.
    let handle = unsafe { OpenFileMappingW(FILE_MAP_READ, 0, name.as_ptr()) };
    if handle.is_null() {
        return false;
    }
    unsafe { CloseHandle(handle) };
    true
}

impl AudioRate {
    // Open read-only at the panel's 500 ms cadence. Never pin a dead
    // writer's mapping if playback ends or a new renderer takes over.
    pub fn poll(&mut self) -> Option<u32> {
        let Some(view) = View::open() else {
            self.hz = None;
            return None;
        };
        self.read_link(&view.records()[1], || unsafe { GetTickCount() }, connected)
    }

    #[cfg(test)]
    fn sample(&mut self, record: &Record, clock: impl FnOnce() -> u32) -> Option<u32> {
        self.read_link(record, clock, |_, _| panic!("legacy rate has no link"))
    }

    fn read_link(
        &mut self,
        record: &Record,
        clock: impl FnOnce() -> u32,
        alive: impl FnOnce(u32, u32) -> bool,
    ) -> Option<u32> {
        // ControlStatus.h reserves these bytes for AR. Legacy state codes
        // without the tag must not be treated as a sample rate.
        match record.read(|values| {
            let word =
                |offset: usize| std::array::from_fn::<_, 4, _>(|i| values[offset + i].load(SeqCst));
            let hz = u32::from_le_bytes(word(92));
            let token = u32::from_le_bytes(word(85)) & 0xff_ffff;
            let link = (token != 0).then(|| (record.owner.load(SeqCst), token));
            (
                (word(88) == *b"RATE" && (32_000..=192_000).contains(&hz)).then_some(hz),
                link,
            )
        }) {
            Report::Ready(tick, (hz, link)) => {
                self.tick = tick;
                self.hz = hz;
                self.link = link;
            }
            Report::Missing => *self = Self::default(),
            Report::Publishing => {}
        }
        // Only formats have connection lifetime. The other status fields
        // and pre-link AR releases still require a fresh sample heartbeat.
        let expired = match self.link {
            Some((owner, token)) => owner == 0 || !alive(owner, token),
            None => clock().wrapping_sub(self.tick) > TTL_MS,
        };
        if expired {
            self.hz = None;
        }
        self.hz
    }
}

#[cfg(test)]
struct Page {
    available: bool,
    tick: u32,
    values: [State; 96],
}

#[cfg(test)]
impl Default for Page {
    fn default() -> Self {
        Self {
            available: false,
            tick: 0,
            values: [State::Unknown; 96],
        }
    }
}

#[cfg(test)]
impl Page {
    fn read(&mut self, record: &Record, clock: impl FnOnce() -> u32) -> bool {
        // A concurrent publish can wait for the next heartbeat. Retain the
        // last coherent report, but never extend its expiry after a torn read.
        let mut values = self.values;
        let mut available = self.available;
        match record.read(|data| std::array::from_fn(|i| State::from(data[i].load(SeqCst)))) {
            Report::Ready(tick, snapshot) => {
                available = true;
                self.tick = tick;
                values = snapshot;
            }
            Report::Missing => available = false,
            Report::Publishing => {}
        }
        available &= clock().wrapping_sub(self.tick) <= TTL_MS;
        if !available {
            values.fill(State::Unknown);
        }
        let changed = self.values != values || self.available != available;
        self.available = available;
        self.values = values;
        changed
    }
}

#[cfg(test)]
#[derive(Default)]
pub struct Reader {
    view: Option<View>,
    pages: [Page; 2],
}

#[cfg(test)]
impl Reader {
    pub fn refresh(&mut self) -> bool {
        if self.view.is_none() {
            self.view = View::open();
        }
        let Some(view) = &self.view else { return false };
        let mut changed = false;
        for (page, record) in self.pages.iter_mut().zip(view.records()) {
            changed |= page.read(record, || unsafe { GetTickCount() });
        }
        changed
    }

    pub fn get(&self, page: usize, slot: usize) -> State {
        self.pages
            .get(page)
            .and_then(|p| p.values.get(slot))
            .copied()
            .unwrap_or(State::Unknown)
    }

    pub fn available(&self, page: usize) -> bool {
        self.pages.get(page).is_some_and(|p| p.available)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn paused_format_lives_until_disconnect_or_process_exit() {
        let r = Record {
            sequence: AtomicU32::new(2),
            magic: AtomicU32::new(MAGIC),
            tick: AtomicU32::new(100),
            owner: AtomicU32::new(37),
            values: std::array::from_fn(|_| AtomicU8::new(0)),
        };
        let set = |id: u32, hz: u32| {
            for (v, b) in r.values[85..].iter().zip(
                id.to_le_bytes()[..3]
                    .iter()
                    .copied()
                    .chain(*b"RATE")
                    .chain(hz.to_le_bytes()),
            ) {
                v.store(b, SeqCst);
            }
        };
        set(0x123456, 44100);
        let mut cc = AudioRate::default();
        let live = |pid, id| (pid, id) == (37, 0x123456);
        // CC can start hours after the last sample; repeated reads and
        // a partially written snapshot must retain the paused format.
        assert_eq!(cc.read_link(&r, || 7_200_000, live), Some(44100));
        r.sequence.store(3, SeqCst);
        assert_eq!(cc.read_link(&r, || 8_000_000, live), Some(44100));
        set(0x123457, 96000);
        r.sequence.store(4, SeqCst);
        assert_eq!(
            cc.read_link(&r, || 8_100_000, |pid, id| (pid, id) == (37, 0x123457)),
            Some(96000)
        );
        assert_eq!(cc.read_link(&r, || 8_100_010, |_, _| false), None);
        r.magic.store(0, SeqCst);
        assert_eq!(cc.read_link(&r, || 8_100_020, |_, _| true), None);
    }

    #[test]
    fn audio_rate_ignores_legacy_invalid_expired_and_torn_reports() {
        let r = Record {
            sequence: AtomicU32::new(2),
            magic: AtomicU32::new(MAGIC),
            tick: AtomicU32::new(u32::MAX - 1),
            owner: AtomicU32::new(42),
            values: std::array::from_fn(|_| AtomicU8::new(0)),
        };
        let write = |offset: usize, bytes: [u8; 4]| {
            for (i, v) in bytes.into_iter().enumerate() {
                r.values[offset + i].store(v, SeqCst);
            }
        };
        let mut reader = AudioRate::default();
        write(92, 44_100u32.to_le_bytes());
        assert_eq!(reader.sample(&r, || 100), None);
        write(88, *b"RATE");
        assert_eq!(reader.sample(&r, || 100), Some(44_100));
        r.sequence.store(3, SeqCst);
        write(92, 96_000u32.to_le_bytes());
        r.tick.store(2000, SeqCst);
        assert_eq!(reader.sample(&r, || 2000), Some(44_100));
        assert_eq!(reader.sample(&r, || TTL_MS), None);
        r.sequence.store(4, SeqCst);
        assert_eq!(reader.sample(&r, || TTL_MS), Some(96_000));
        r.magic.store(0, SeqCst);
        assert_eq!(reader.sample(&r, || TTL_MS), None);
        r.magic.store(MAGIC, SeqCst);
        for hz in [0u32, 31_999, 32_000, 48_000, 192_000, 192_001] {
            write(92, hz.to_le_bytes());
            assert_eq!(
                reader.sample(&r, || TTL_MS),
                (32_000..=192_000).contains(&hz).then_some(hz)
            );
        }
    }

    #[test]
    fn coherent_report_expires_without_repainting_on_identical_heartbeats() {
        let record = Record {
            sequence: AtomicU32::new(2),
            magic: AtomicU32::new(MAGIC),
            tick: AtomicU32::new(u32::MAX - 10),
            owner: AtomicU32::new(42),
            values: std::array::from_fn(|i| AtomicU8::new(i as u8)),
        };
        let mut reader = Reader::default();
        assert!(reader.pages[1].read(&record, || 15));
        assert!(reader.available(1));
        assert!(!reader.available(0));
        assert_eq!(reader.get(0, 2), State::Unknown);
        assert_eq!(reader.get(1, 2), State::Active);
        assert_eq!(reader.get(1, 6), State::Deferred);
        assert_eq!(reader.get(1, 7), State::Idle);
        assert_eq!(reader.get(1, 84), State::Unknown);
        assert_eq!(reader.get(1, 96), State::Unknown);
        record.tick.store(100, SeqCst);
        record.sequence.store(4, SeqCst);
        assert!(!reader.pages[1].read(&record, || 101));
        record.sequence.store(5, SeqCst);
        record.values[2].store(4, SeqCst);
        assert!(!reader.pages[1].read(&record, || 100 + TTL_MS));
        assert_eq!(reader.get(1, 2), State::Active);
        assert!(reader.pages[1].read(&record, || 101 + TTL_MS));
        assert!(!reader.available(1));
        assert_eq!(reader.get(1, 2), State::Unknown);
        record.sequence.store(6, SeqCst);
        record.tick.store(5000, SeqCst);
        assert!(reader.pages[1].read(&record, || 5001));
        assert_eq!(reader.get(1, 2), State::Off);
        record.magic.store(0, SeqCst);
        assert!(reader.pages[1].read(&record, || 5002));
        assert_eq!(reader.get(1, 2), State::Unknown);
        record.magic.store(MAGIC, SeqCst);
        assert!(reader.pages[1].read(&record, || 5003));
        record.sequence.store(0, SeqCst);
        assert!(reader.pages[1].read(&record, || 5004));
        assert_eq!(reader.get(1, 2), State::Unknown);
    }
}
