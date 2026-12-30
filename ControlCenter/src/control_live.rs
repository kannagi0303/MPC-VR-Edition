//! Live.v2 wire layout shared with ControlLive.h. Only the owner of the v1
//! writer mutex may publish. Renderer threads never wait for a writer.
use crate::config::Field;
use std::sync::atomic::{AtomicU32, AtomicU64, Ordering::SeqCst};
use windows_sys::Win32::{
    Foundation::{CloseHandle, HANDLE, INVALID_HANDLE_VALUE},
    System::{Memory::*, SystemInformation::GetTickCount},
};

#[repr(C)]
struct Record {
    sequence: AtomicU32,
    tick: AtomicU32,
    mode: AtomicU32,
    changed: AtomicU32,
    magic: AtomicU32,
    _reserved: AtomicU32,
    revisions: [AtomicU32; 32],
    values: [AtomicU64; 96],
    response: AtomicU64,
}
const _: () = assert!(size_of::<Record>() == 928 && std::mem::offset_of!(Record, values) == 152);
// Must match Reader::poll in ControlLive.h (DWORD tick arithmetic).
const PREVIEW_TTL_MS: u32 = 3000;
#[derive(Clone, PartialEq)]
pub struct Snapshot {
    values: [f64; 96],
    changed: u32,
}
impl Snapshot {
    pub fn collect(
        page: usize,
        fields: &[Field],
        before: &[f64],
        current: impl Fn(usize) -> f64,
    ) -> Option<Self> {
        if fields.len() != before.len() {
            return None;
        }
        let mut snap = Self {
            values: [-1.; 96],
            changed: 0,
        };
        let mut high_drivers = 0u64;
        for (i, f) in fields.iter().enumerate() {
            let v = current(i);
            if !v.is_finite() {
                return None;
            }
            if f.rules.page != page || f.rules.slot >= 96 {
                return None;
            }
            let slot = f.rules.slot;
            snap.values[slot] = v;
            if v != before[i] {
                // Driver11..63 fit exactly in the 53-bit integer precision of
                // one spare f64. Keep the v2 shared bit for older renderers.
                if page == 1 && (31..=83).contains(&slot) {
                    high_drivers |= 1u64 << (slot - 31);
                }
                // AR's last settings field shares bit 31 with Driver11..63.
                // Older clients leave slot 85 at -1. Mark explicit toggle
                // edits separately so a toggle cannot replace driver sizes.
                if page == 1 && slot == 84 {
                    snap.values[85] = if snap.changed >> 31 == 0 { 1. } else { 2. };
                }
                snap.changed |= 1u32 << slot.min(31);
            }
        }
        if high_drivers != 0 {
            snap.values[86] = high_drivers as f64;
        }
        Some(snap)
    }
}
impl Record {
    fn renew_preview(&self, now: u32, data: &Snapshot) -> Option<u32> {
        if now.wrapping_sub(self.tick.load(SeqCst)) <= PREVIEW_TTL_MS {
            self.tick.store(now, SeqCst);
            return None;
        }
        // A timed-out v2 reader remembers the last sequence and ignores tick
        // updates until the writer publishes a new, coherent preview.
        let seq = self.begin();
        self.finish(seq, 1, Some(data));
        Some(seq)
    }
    fn begin(&self) -> u32 {
        let odd = self.sequence.load(SeqCst) | 1;
        self.sequence.store(odd, SeqCst);
        odd.wrapping_add(1).max(2)
    }
    fn finish(&self, seq: u32, mode: u32, data: Option<&Snapshot>) {
        if let Some(s) = data {
            for (dest, v) in self.values.iter().zip(&s.values) {
                dest.store(v.to_bits(), SeqCst);
            }
            if mode == 2 {
                for (i, r) in self.revisions.iter().enumerate() {
                    if s.changed & (1u32 << i) != 0 {
                        r.store(seq, SeqCst);
                    }
                }
            }
        }
        self.changed.store(data.map_or(0, |s| s.changed), SeqCst);
        self.mode.store(mode, SeqCst);
        self.tick.store(unsafe { GetTickCount() }, SeqCst);
        self.magic.store(0x4D504302, SeqCst);
        self.sequence.store(seq, SeqCst);
    }
}
pub struct ControlLive {
    mapping: HANDLE,
    view: MEMORY_MAPPED_VIEW_ADDRESS,
    active: [Option<Snapshot>; 2],
    awaiting: [Option<(usize, u32)>; 2],
    pub status: [&'static str; 2],
}
impl ControlLive {
    pub fn open(available: [bool; 2]) -> Result<Self, String> {
        let name: Vec<u16> = r"Local\MPCEdition.Live.v2"
            .encode_utf16()
            .chain([0])
            .collect();
        let bytes = size_of::<Record>() * 4;
        let mapping = unsafe {
            CreateFileMappingW(
                INVALID_HANDLE_VALUE,
                std::ptr::null(),
                PAGE_READWRITE,
                0,
                bytes as u32,
                name.as_ptr(),
            )
        };
        if mapping.is_null() {
            return Err("Live settings unavailable.".into());
        }
        let view = unsafe { MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, bytes) };
        if view.Value.is_null() {
            unsafe { CloseHandle(mapping) };
            return Err("Cannot access live settings.".into());
        }
        let s = Self {
            mapping,
            view,
            active: [None, None],
            awaiting: [None, None],
            status: [""; 2],
        };
        for (page, enabled) in available.into_iter().enumerate() {
            if !enabled {
                continue;
            }
            let r = s.record(page);
            if r.mode.load(SeqCst) == 1 || r.sequence.load(SeqCst) & 1 != 0 {
                r.finish(r.begin(), 0, None);
            }
        }
        Ok(s)
    }
    fn record(&self, i: usize) -> &Record {
        // The mapping contains four aligned records and lives until Drop.
        unsafe { &(*self.view.Value.cast::<[Record; 4]>())[i] }
    }
    pub fn update(&mut self, page: usize, data: Snapshot, commit: bool) {
        if data.changed == 0 {
            self.cancel(page);
            return;
        }
        if !commit && self.active[page].as_ref() == Some(&data) {
            return;
        }
        let r = self.record(page);
        let next = r.begin();
        let pending = if commit {
            let saved = self.record(page + 2);
            let seq = saved.begin();
            saved.finish(seq, 2, Some(&data));
            r.finish(next, 0, None);
            (page + 2, seq)
        } else {
            r.finish(next, 1, Some(&data));
            (page, next)
        };
        self.awaiting[page] = Some(pending);
        self.active[page] = (!commit).then_some(data);
        self.status[page] = "";
    }
    pub fn previewing(&self, page: usize) -> bool {
        self.active[page].is_some()
    }
    pub fn cancel(&mut self, page: usize) {
        if self.active[page].take().is_some() {
            let r = self.record(page);
            r.finish(r.begin(), 0, None);
            self.awaiting[page] = None;
            self.status[page] = "";
        }
    }
    pub(crate) fn heartbeat(&mut self) -> bool {
        let mut redraw = false;
        for page in 0..2 {
            if let Some(data) = &self.active[page]
                && let Some(seq) = self
                    .record(page)
                    .renew_preview(unsafe { GetTickCount() }, data)
            {
                self.awaiting[page] = Some((page, seq));
                self.status[page] = "";
                redraw = true;
            }
            if let Some((index, seq)) = self.awaiting[page] {
                let answer = self.record(index).response.load(SeqCst);
                if answer >> 32 != u64::from(seq) {
                    continue;
                }
                self.awaiting[page] = None;
                self.status[page] = match answer as u32 {
                    1 => "Renderer received changes.",
                    2 => "Some settings do not apply to this source.",
                    3 => "Some changes take effect next time you open a video.",
                    4 => "Frame generation enabled.",
                    5 => "Frame generation off.",
                    _ => "",
                };
                redraw = true;
            }
        }
        redraw
    }
}
impl Drop for ControlLive {
    fn drop(&mut self) {
        self.cancel(0);
        self.cancel(1);
        unsafe {
            UnmapViewOfFile(self.view);
            CloseHandle(self.mapping);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn expired_preview_gets_one_new_sequence_without_touching_commits() {
        let record = Record {
            sequence: 2.into(),
            tick: (u32::MAX - 999).into(),
            mode: 1.into(),
            changed: 0.into(),
            magic: 0x4D504302.into(),
            _reserved: 0.into(),
            revisions: std::array::from_fn(|_| 8.into()),
            values: std::array::from_fn(|_| 0.into()),
            response: ((2u64 << 32) | 1).into(),
        };
        let mut data = Snapshot {
            values: [-1.; 96],
            changed: 1 << 31,
        };
        data.values[84] = 0.;
        data.values[85] = 1.;
        assert_eq!(record.renew_preview(2000, &data), None);
        assert_eq!(record.sequence.load(SeqCst), 2);
        assert_eq!(record.renew_preview(5001, &data), Some(4));
        assert_eq!(record.sequence.load(SeqCst), 4);
        assert_eq!(record.mode.load(SeqCst), 1);
        assert_eq!(record.changed.load(SeqCst), data.changed);
        assert_eq!(record.values[85].load(SeqCst), 1f64.to_bits());
        assert_eq!(record.revisions[31].load(SeqCst), 8);
        assert_ne!(record.response.load(SeqCst) >> 32, 4);
        let now = record.tick.load(SeqCst);
        assert_eq!(record.renew_preview(now.wrapping_add(500), &data), None);
    }

    #[test]
    fn video_route_dependencies() {
        let fields = crate::schema::bundled(0, false);
        let rules = |key: &str| fields.iter().find(|f| f.key == key).unwrap().rules;
        for bits in 0..16 {
            let read = |key: &str| {
                let bit = match key {
                    "UseD3D11" => 1,
                    "VPScaling" => 2,
                    "DlssSRSourceLimit" => 4,
                    "JvrFlatView" => 8,
                    _ => return None,
                };
                Some(if bits & bit == 0 { 0. } else { 1. })
            };
            let enabled = |key| crate::schema::enabled(rules(key).requires, read);
            assert_eq!(enabled("VPSuperResolution"), bits & 7 == 3);
            assert_eq!(enabled("DlssSRSourceLimit"), bits & 1 != 0);
            assert_eq!(enabled("JvrFlatView"), bits & 1 != 0);
            for key in ["JvrEye", "JvrVerticalFraming", "JvrReprojection"] {
                assert_eq!(enabled(key), bits & 9 == 9);
            }
        }
    }

    // Keep the borrowed records alive for the whole exercise. No shared
    // session or OS handle destructor is involved.
    fn with_records(run: impl FnOnce(&mut ControlLive)) {
        let mut records: [Record; 4] = unsafe { std::mem::zeroed() };
        let mut live = std::mem::ManuallyDrop::new(ControlLive {
            mapping: std::ptr::null_mut(),
            view: MEMORY_MAPPED_VIEW_ADDRESS {
                Value: records.as_mut_ptr().cast(),
            },
            active: [None, None],
            awaiting: [None, None],
            status: [""; 2],
        });
        run(&mut live);
    }

    #[test]
    fn video_engine_order_and_preset_switches() {
        for depth in [false, true] {
            let fields = crate::schema::bundled(0, depth);
            let values = |flow: f64, preset: f64, order: f64| {
                fields
                    .iter()
                    .map(|f| match f.key {
                        "MfgMultiplier" => 1.,
                        "OpticalFlowOnly" => flow,
                        "MfgPreset" => preset,
                        "MfgProcessingMode" => order,
                        _ => f.default,
                    })
                    .collect::<Vec<_>>()
            };
            let initial = values(0., 0., 0.);
            let general = values(0., 65., 0.);
            let optical = values(1., 65., 1.);
            let performance = values(0., 67., 1.);
            let diff =
                |from: &[f64], to: &[f64]| Snapshot::collect(0, &fields, from, |i| to[i]).unwrap();
            with_records(|live| {
                live.update(0, diff(&initial, &general), true);
                let saved_preset = live.record(2).sequence.load(SeqCst);
                assert_eq!(live.record(2).changed.load(SeqCst), 1 << 7);
                // Flow disables the preset editor, but must preserve its value.
                live.update(0, diff(&general, &optical), true);
                let saved = live.record(2);
                let seq = saved.sequence.load(SeqCst);
                assert_eq!(saved.changed.load(SeqCst), (1 << 6) | (1 << 8));
                assert_eq!(saved.revisions[6].load(SeqCst), seq);
                assert_eq!(saved.revisions[7].load(SeqCst), saved_preset);
                assert_eq!(saved.revisions[8].load(SeqCst), seq);
                assert_eq!(saved.revisions[9].load(SeqCst), 0);
                for _ in 0..50 {
                    live.update(0, diff(&optical, &performance), false);
                    let preview = live.record(0);
                    assert_eq!(preview.changed.load(SeqCst), (1 << 6) | (1 << 7));
                    assert_eq!(preview.values[7].load(SeqCst), 67_f64.to_bits());
                    live.update(0, diff(&optical, &general), false);
                    assert_eq!(live.record(0).changed.load(SeqCst), (1 << 6) | (1 << 8));
                }
                live.cancel(0);
                assert_eq!(live.record(0).mode.load(SeqCst), 0);
                assert_eq!(live.record(2).sequence.load(SeqCst), seq);
                for (slot, v) in [(6, 1_f64), (7, 65.), (8, 1.)] {
                    assert_eq!(live.record(2).values[slot].load(SeqCst), v.to_bits());
                }
            });
        }
    }

    #[test]
    fn video_route_apply_then_preview_and_cancel() {
        with_records(|live| {
            for depth in [false, true] {
                let f = crate::schema::bundled(0, depth);
                let original: Vec<_> = f.iter().map(|v| v.default).collect();
                let after: Vec<_> = f
                    .iter()
                    .map(|v| match v.key {
                        "VPSuperResolution" => 3.,
                        "VPScaling" => 0.,
                        "DlssSRSourceLimit" => 4.,
                        "JvrFlatView" => 1.,
                        _ => v.default,
                    })
                    .collect();
                let snap = Snapshot::collect(0, &f, &original, |j| after[j]).unwrap();
                assert_eq!(snap.changed, (1 << 10) | (1 << 11) | (1 << 12) | (1 << 20));
                live.update(0, snap.clone(), false);
                let seq = live.record(0).sequence.load(SeqCst);
                live.update(0, snap.clone(), false);
                assert_eq!(live.record(0).sequence.load(SeqCst), seq);
                live.update(0, snap.clone(), true);
                assert_eq!(live.record(0).mode.load(SeqCst), 0);
                let saved = live.record(2).sequence.load(SeqCst);
                let revert = Snapshot::collect(0, &f, &after, |j| original[j]).unwrap();
                let baseline = Snapshot::collect(0, &f, &after, |j| after[j]).unwrap();
                for _ in 0..50 {
                    live.update(0, revert.clone(), false);
                    assert_eq!(live.record(0).mode.load(SeqCst), 1);
                    live.update(0, baseline.clone(), false);
                    assert_eq!(live.record(0).mode.load(SeqCst), 0);
                }
                live.update(0, revert, false);
                live.cancel(0);
                assert_eq!(live.record(0).mode.load(SeqCst), 0);
                assert_eq!(live.record(2).sequence.load(SeqCst), saved);
                assert_eq!(live.record(2).changed.load(SeqCst), snap.changed);
                for (slot, value) in [(10, 3_f64), (11, 0.), (12, 4.), (20, 1.)] {
                    assert_eq!(live.record(2).values[slot].load(SeqCst), value.to_bits());
                    assert_eq!(live.record(2).revisions[slot].load(SeqCst), saved);
                }
            }
        });
    }

    #[test]
    fn calibration_distinguishes_high_driver_updates() {
        let fields = crate::schema::bundled(1, false);
        let before: Vec<_> = fields.iter().map(|f| f.default).collect();
        for enabled in [0., 1.] {
            let mut initial = before.clone();
            initial[84] = enabled;
            for (driver, toggle, marker) in
                [(true, false, -1.), (false, true, 1.), (true, true, 2.)]
            {
                let snap = Snapshot::collect(1, &fields, &initial, |i| match i {
                    83 if driver => 15.,
                    84 if toggle => 1. - enabled,
                    _ => initial[i],
                })
                .unwrap();
                assert_eq!(snap.changed, 1u32 << 31);
                assert_eq!(snap.values[85], marker);
                assert_eq!(
                    snap.values[86],
                    if driver { (1u64 << 52) as f64 } else { -1. }
                );
            }
        }
        for (limit, expected) in [(31, 1u64), (83, (1u64 << 53) - 1)] {
            let snap = Snapshot::collect(1, &fields, &before, |i| {
                if (31..=limit).contains(&i) {
                    before[i] + 1.
                } else {
                    before[i]
                }
            })
            .unwrap();
            assert_eq!(snap.values[86] as u64, expected);
        }
    }
    #[test]
    fn fixed_slots_survive_optional_fields() {
        for (page, slot) in [(0, 18), (1, 83)] {
            let fields = crate::schema::bundled(page, false);
            let before: Vec<_> = fields.iter().map(|f| f.default).collect();
            let snap = Snapshot::collect(page, &fields, &before, |i| {
                if fields[i].rules.slot == slot {
                    before[i] + 1.
                } else {
                    before[i]
                }
            })
            .unwrap();
            assert_eq!(snap.changed, 1u32 << slot.min(31));
            if page == 0 {
                assert_eq!(snap.values[17], -1.);
                assert_eq!(snap.values[24], -1.);
            }
            // All fields are integers or arrays of atomics with valid zero bits.
            let record: Record = unsafe { std::mem::zeroed() };
            let seq = record.begin();
            assert_eq!(record.sequence.load(SeqCst), 1);
            record.finish(seq, 2, Some(&snap));
            assert_eq!(record.revisions[slot.min(31)].load(SeqCst), seq);
            assert_eq!(
                record.values[slot].load(SeqCst),
                snap.values[slot].to_bits()
            );
        }
    }
}
