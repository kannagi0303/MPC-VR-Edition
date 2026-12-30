// SPDX-License-Identifier: GPL-3.0-or-later
// Execute the production native and Edition persistence bodies without HKCU.
#include "stdafx.h"
#include <map>
#include <iostream>
#include <stdexcept>
#include "IVideoRenderer.h"
#include "Helper.h"

struct MemoryRegistry {
    std::map<std::wstring, DWORD> values;
    std::map<std::wstring, std::wstring> strings;
    bool denyWrites = false;
    LSTATUS QueryDWORDValue(LPCWSTR key, DWORD& value) {
        const auto i = values.find(key);
        if (i == values.end()) return ERROR_FILE_NOT_FOUND;
        value = i->second; return ERROR_SUCCESS;
    }
    LSTATUS QueryStringValue(LPCWSTR key, LPWSTR value, ULONG* count) {
        const auto i = strings.find(key);
        if (i == strings.end()) return ERROR_FILE_NOT_FOUND;
        if (i->second.size() + 1 > *count) return ERROR_MORE_DATA;
        wcscpy_s(value, *count, i->second.c_str());
        *count = ULONG(i->second.size() + 1); return ERROR_SUCCESS;
    }
    LSTATUS SetDWORDValue(LPCWSTR key, DWORD value) {
        if (denyWrites) return ERROR_ACCESS_DENIED;
        values[key] = value; strings.erase(key); return ERROR_SUCCESS;
    }
    LSTATUS SetStringValue(LPCWSTR key, LPCWSTR value) {
        if (denyWrites) return ERROR_ACCESS_DENIED;
        strings[key] = value; values.erase(key); return ERROR_SUCCESS;
    }
};
#define CRegKey MemoryRegistry
#include "Edition/SettingsRegistry.cpp"
#include "Edition/RendererSettings.h"
struct SettingsPersistence {
    static void ReadSettings(CRegKey&, Settings_t&);
    static void WriteSettings(CRegKey&, const Settings_t&);
};
#include "SettingsPersistence.generated.inc"
#undef CRegKey
#include "Edition/ControlVideoState.h"
#include "Edition/ControlCenterShortcut.h"

static_assert(!edition::cc::canLaunch(INVALID_FILE_ATTRIBUTES));
static_assert(!edition::cc::canLaunch(FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY));
static_assert(edition::cc::canLaunch(FILE_ATTRIBUTE_ARCHIVE));

static void Require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

#include "../../../../ControlStatus.h"

static void CheckStatusMailbox() {
    using namespace EditionStatus;
    const auto name = L"Local\\MPCEdition.Synthetic." + std::to_wstring(GetCurrentProcessId());
    Writer audio(1, name.c_str());
    Writer previous(0, name.c_str());
    HANDLE handle = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
    Require(handle != nullptr, "synthetic mapping");
    const auto view = static_cast<const Record*>(MapViewOfFile(handle, FILE_MAP_READ, 0, 0, 224));
    CloseHandle(handle);
    Require(view && audio.due() && previous.due(), "both channels ready");
    Report report{};
    report.set(95, Inapplicable);
    audio.publish(report);
    report.set(0, Preparing);
    previous.publish(report);
    Require(view[0].report.values[0] == Preparing && view[1].report.values[0] == Unknown, "page isolation");
    {
        Writer video(0, name.c_str());
        Require(video.due(), "replacement ready");
        report.set(0, Active);
        video.publish(report);
        Require(view[0].magic == 0x4d505301 && !(view[0].sequence & 1) &&
            view[0].report.values[0] == Active, "coherent status");
    }
    Require(!view[0].magic && view[1].report.values[95] == Inapplicable, "independent retirement");
    UnmapViewOfFile(view);
}
static void CheckGenerationSwitch() {
    namespace cc = edition::control;
    cc::Generation gate;
    Settings_t settings;
    settings.iMfgMultiplier = 7;
    EditionControl::Frame frame{};
    frame.mode = 1;
    frame.changed = cc::bit(cc::Auto);
    Require(cc::valid(frame) && !(cc::Deferred & frame.changed), "switch must be live");
    gate.consume(frame, settings);
    Require(gate.preview && !gate.requested && settings.iMfgMultiplier == 7, "transient off");
    gate.consume({},settings);
    Require(!gate.preview && gate.requested == 7, "cancel or heartbeat expiry");
    for (int i=0;i<100;++i) {
        frame.values[cc::Auto] = i%2;
        gate.consume(frame,settings);
        Require(gate.requested == (i%2?7u:0u) && settings.iMfgMultiplier == 7, "rapid toggles");
    }
    frame.values[cc::Auto] = 0;
    frame.mode = 2;
    gate.consume(frame,settings);
    Require(!gate.preview && !gate.requested && !settings.iMfgMultiplier, "apply off");
    frame.mode = 1;
    frame.values[cc::Auto] = 1;
    gate.consume(frame,settings);
    Require(gate.requested == 7 && !settings.iMfgMultiplier, "preview on after apply");
    frame.changed = cc::bit(cc::Tone);
    gate.consume(frame,settings);
    Require(!gate.requested && !gate.preview, "restore when only another setting remains dirty");
    frame.changed = cc::bit(cc::Auto);
    frame.mode = 2;
    gate.consume(frame,settings);
    Require(settings.iMfgMultiplier == 7 && gate.requested == 7, "apply on");
    std::cout << "PASS: live generation off/on, cancel, apply and rapid toggles.\n";
}

static void CheckLiveRouting() {
    namespace cc = edition::control;
    cc::RoutingState route;
    Settings_t saved;
    saved.bVPScaling = true;
    saved.iVPSuperRes = saved.iDlssSRSourceLimit = 0;
    saved.bDlssSRDlaa = saved.bDlssSR = saved.bJvrFlatView = false;
    saved.iJvrEye = 0;
    EditionControl::Frame frame{};
    frame.mode = 1;
    frame.changed = cc::Routing | cc::bit(cc::Eye);
    frame.values[cc::Vsr] = 3;
    frame.values[cc::Sr] = 4;
    frame.values[cc::Projection] = frame.values[cc::Eye] = 1;
    Require(cc::valid(frame) && !(cc::Routing & cc::Deferred), "valid live routing slots");
    route.consume(frame, saved);
    auto next = route.effective(saved);
    Require(route.pending && route.previewMask == cc::Routing && next.iVPSuperRes == 3 &&
        !next.bVPScaling && next.bDlssSR && next.bDlssSRDlaa && next.iDlssSRSourceLimit == 4 &&
        next.bJvrFlatView && !next.iJvrEye, "route does not override eye selection");
    Require(saved.bVPScaling && !saved.iVPSuperRes && !saved.bDlssSR &&
        !saved.iDlssSRSourceLimit && !saved.bJvrFlatView, "preview does not mutate committed route");
    route.pending = false;
    frame.values[cc::Eye] = 0;
    route.consume(frame, saved);
    Require(!route.pending, "unrelated cumulative edits do not restart live routing");
    frame.changed = cc::bit(cc::Sr);
    route.consume(frame, saved);
    next = route.effective(saved);
    Require(route.pending && next.bVPScaling && !next.iVPSuperRes && next.bDlssSR &&
        !next.bJvrFlatView, "reverting part of a preview restores the missing slots");
    route.pending = false;
    frame.mode = 2;
    route.consume(frame, saved);
    Require(!route.pending && !route.previewMask && saved.iDlssSRSourceLimit == 4 &&
        saved.bDlssSR && saved.bDlssSRDlaa, "apply an admitted route without a second restart");

    frame.mode = 1;
    for (unsigned i = 0; i < 100; ++i) {
        frame.values[cc::Sr] = i % 5;
        route.consume(frame, saved);
        next = route.effective(saved);
        Require(route.pending && next.iDlssSRSourceLimit == int(i % 5) &&
            next.bDlssSR == (i % 5 != 0) && next.bDlssSRDlaa == next.bDlssSR &&
            saved.iDlssSRSourceLimit == 4, "rapid changes retain only latest SR target");
    }
    frame.values[cc::Sr] = 0;
    frame.mode = 2;
    route.consume(frame, saved);
    frame.mode = 1;
    frame.changed = cc::bit(cc::Vsr);
    route.consume(frame, saved);
    Require(!saved.bDlssSR && !saved.bDlssSRDlaa && route.effective(saved).iVPSuperRes == 3,
        "new preview after an unadmitted commit");
    route.pending = false;
    route.consume({}, saved);
    Require(route.pending && !route.previewMask && !route.effective(saved).iVPSuperRes &&
        !route.effective(saved).bDlssSR, "cancel or timeout returns to the last commit");
    route.pending = false;
    frame.changed = cc::bit(cc::Tone);
    route.consume(frame, saved);
    Require(!route.pending, "other controls do not touch routing");
    std::cout << "PASS: live VP, VSR, SR and projection routes, rapid changes, apply and cancel.\n";
}

static void CheckGenerationRouting() {
    namespace cc = edition::control;
    cc::RoutingState route;
    Settings_t saved;
    saved.iMfgMultiplier = 7;
    saved.iMfgProcessingMode = 0;
    saved.SetMfgPreset('A');
    saved.SetFlowOnly(false);
    for (bool flow : {false, true}) {
        for (bool nextFlow : {false, true}) {
            for (unsigned order : {0u, 1u}) {
                for (unsigned preset : {0u, 65u, 67u}) {
                    auto next = saved;
                    next.SetFlowOnly(nextFlow);
                    next.SetMfgPreset(preset);
                    next.iMfgProcessingMode = order;
                    const auto plan = cc::GenerationChange::plan(flow, 'A', 0, next);
                    const bool replace = flow != nextFlow || (!nextFlow && preset != 'A');
                    Require(plan.engine == (flow != nextFlow) && plan.replace == replace &&
                        plan.order == (order != 0) && !plan.drain(false) &&
                        plan.drain(true) == (replace || order), "generation boundary and reuse policy");
                }
            }
        }
    }
    EditionControl::Frame frame{};
    frame.mode = 1;
    frame.changed = cc::GenerationRouting;
    Require((cc::Routing & frame.changed) == frame.changed && cc::Deferred == cc::bit(cc::Startup),
        "only startup remains deferred");
    frame.values[cc::Preset] = 'B';
    Require(!cc::valid(frame), "reject unsupported preset");
    for (unsigned i = 0; i < 100; ++i) {
        const unsigned preset = i % 3 == 0 ? 'C' : i % 3 == 1 ? 'A' : 0;
        frame.values[cc::Preset] = preset;
        frame.values[cc::Flow] = i % 2;
        frame.values[cc::Order] = (i / 2) % 2;
        Require(cc::valid(frame), "valid generation route");
        route.consume(frame, saved);
        const auto view = route.effective(saved);
        Require(route.pending && view.FlowOnly() == bool(i % 2) && view.MfgPreset() == preset &&
            view.iMfgProcessingMode == (i / 2) % 2 && view.iMfgMultiplier == 7,
            "rapid preview selects the latest engine, preset and processing order");
        Require(!saved.FlowOnly() && saved.MfgPreset() == 'A' && !saved.iMfgProcessingMode,
            "preview leaves committed generation route untouched");
        route.pending = false;
        route.consume(frame, saved);
        Require(!route.pending, "unchanged preview must not restart generation");
    }
    frame.mode = 2;
    route.consume(frame, saved);
    Require(!route.pending && !route.previewMask && saved.FlowOnly() &&
        saved.MfgPreset() == 'C' && saved.iMfgProcessingMode == 1,
        "committing the admitted generation route does not restart it");
    frame.mode = 1;
    frame.changed = cc::bit(cc::Flow) | cc::bit(cc::Sr);
    frame.values[cc::Flow] = 0;
    frame.values[cc::Sr] = 3;
    route.consume(frame, saved);
    const auto view = route.effective(saved);
    Require(route.pending && !view.FlowOnly() && view.MfgPreset() == 'C' && view.bDlssSR &&
        view.iMfgProcessingMode == 1, "mixed engine and SR switch retains preset and order");
    route.pending = false;
    route.consume({}, saved);
    Require(route.pending && !route.previewMask && route.effective(saved).FlowOnly() &&
        route.effective(saved).bDlssSR == saved.bDlssSR, "cancel restores all committed routes");
    std::cout << "PASS: live engine, preset and order, rapid changes, mixed SR, apply and cancel.\n";
}

static void CheckPageSnapshot() {
    namespace cc = edition::control;
    const auto name = L"Local\\MPCVR.PageTest." + std::to_wstring(GetCurrentProcessId());
    cc::SavedEdits edits(name.c_str());
    HANDLE mapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name.c_str());
    Require(mapping != nullptr, "isolated CC channel");
    auto records = static_cast<EditionControl::Record*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0));
    Require(records != nullptr, "mapped CC channel");
    auto& commit = records[2];
    commit.magic = 0x4D504302;
    commit.mode = 2;
    commit.changed = cc::bit(cc::Auto) | cc::bit(cc::Tone) | cc::GenerationRouting | cc::bit(cc::Sr);
    const double on = 1, tone = 35, preset = 'A';
    memcpy(&commit.values[cc::Auto], &on, sizeof(on));
    memcpy(&commit.values[cc::Flow], &on, sizeof(on));
    memcpy(&commit.values[cc::Preset], &preset, sizeof(preset));
    memcpy(&commit.values[cc::Order], &on, sizeof(on));
    memcpy(&commit.values[cc::Tone], &tone, sizeof(tone));
    memcpy(&commit.values[cc::Sr], &on, sizeof(on));
    records[0] = commit;
    records[0].mode = 1;
    records[0].sequence = 2;
    Settings_t running;
    running.iMfgMultiplier = running.iMfgProcessingMode = 0;
    running.iDlssSRSourceLimit = 0;
    running.bDlssSRDlaa = running.bDlssSR = false;
    auto page = running;
    int colors[] = {100,100,100,100};
    bool enabled = true;
    edits.merge(page, enabled, colors);
    Require(!page.iMfgMultiplier && colors[3] == 100, "ignore uncommitted CC preview");
    records[0].mode = 0;
    commit.sequence = 2;
    UnmapViewOfFile(records);
    CloseHandle(mapping);
    edits.merge(page, enabled, colors);
    Require(page.iMfgMultiplier == 7 && page.iMfgProcessingMode == 1 && colors[3] == 35 &&
        page.FlowOnly() && page.MfgPreset() == 'A',
        "page opened before next frame must see applied settings");
    Require(page.iDlssSRSourceLimit == 1 && page.bDlssSR && page.bDlssSRDlaa,
        "page sees a committed route before original admission");
    page.bShowStats = true;
    edits.accept(page, running);
    Require(!page.iMfgMultiplier && !page.iMfgProcessingMode && page.bShowStats &&
        page.FlowOnly() == running.FlowOnly() && page.MfgPreset() == running.MfgPreset(),
        "unrelated edit must not activate settings before admission");
    Require(!page.iDlssSRSourceLimit && !page.bDlssSR && !page.bDlssSRDlaa,
        "unrelated edit preserves the active route until original admission");
    colors[3] = 100;
    edits.merge(page, enabled, colors);
    Require(page.iMfgMultiplier == 7 && colors[3] == 35, "later save preserves CC values");
    page.iMfgMultiplier = 0;
    edits.accept(page, running);
    edits.merge(page, enabled, colors);
    Require(!page.iMfgMultiplier && page.iMfgProcessingMode == 1, "explicit native override");
    std::cout << "PASS: isolated CC commit, page snapshot, deferred settings and native override.\n";
}

int main() try {
    CheckStatusMailbox();
    CheckGenerationSwitch();
    CheckLiveRouting();
    CheckGenerationRouting();
    CheckPageSnapshot();
    MemoryRegistry input;
    input.values = {{L"UseD3D11", 0}, {L"TextureFormat", 0xffffffff},
        {L"ChromaUpsampling", 0xffffffff}, {L"Upscaling", 0xffffffff},
        {L"VPSuperResolution", SUPERRES_Always}, {L"MfgMultiplier", 3},
        {L"WaitForExtendedStartup", 1}, {L"ShowFeatureBadges", 0}, {L"ShowEditionDetails", 1}, {L"SharpenLevel", 0xffffffff},
        {L"ZipDepthMode", ZIPDEPTH_Both}, {L"SvdLutStrength", 67},
        {L"MfgLowMotion", 1}, {L"SdrPeakWindowMs", SDR_PEAK_WINDOW_MIN},
        {L"SdrPeakFloorNits", SDR_PEAK_FLOOR_MIN}, {L"SdrPeakSceneCuts", 0}};
    input.strings[L"DlssSRDllPath"] = L"test-only.dll";
    Settings_t loaded;
    const auto peakWindow = loaded.iSdrPeakWindowMs;
    const auto peakFloor = loaded.iSdrPeakFloorNits;
    const auto peakCuts = loaded.bSdrPeakSceneCuts;
    SettingsPersistence::ReadSettings(input, loaded);
    Require(!loaded.bUseD3D11 && loaded.iTexFormat == TEXFMT_AUTOINT, "Native settings validation");
    Require(loaded.iChromaScaling == CHROMA_CatmullRom && loaded.iUpscaling == UPSCALE_Jinc2,
        "Edition fallback policy must follow native validation");
    Require(loaded.iVPSuperRes == SUPERRES_1440p && loaded.iMfgMultiplier == 7,
        "Legacy VSR/MFG migration");
    Require(loaded.bWaitForExtendedStartup && !loaded.bUseZipDepthSr && !loaded.bUseZipDepthMfg &&
        loaded.GetSvdLutStrength() == 67 && !loaded.bMfgLowMotion, "Edition settings and scope");
    Require(!loaded.bShowFeatureBadges && loaded.bShowEditionDetails && loaded.bHideEditionOsd, "Legacy OSD preference migration");
    input.values[L"ShowEditionOSD"] = 1;
    Require(loaded.ShowStartupLogo(), "Missing startup logo setting must default on");
    input.values[L"ShowStartupLogo"] = 0;
    SettingsPersistence::ReadSettings(input, loaded);
    Require(!loaded.ShowStartupLogo(), "Startup logo opt-out ignored");
    Require(!loaded.bShowFeatureBadges && !loaded.bHideEditionOsd, "Independent OSD preference");
    Require(std::wstring(loaded.szDlssSRDllPath) == L"test-only.dll", "Edition string settings");
    Require(loaded.iSdrPeakWindowMs == peakWindow && loaded.iSdrPeakFloorNits == peakFloor &&
        loaded.bSdrPeakSceneCuts == peakCuts, "Preset read must exclude registry-only tuning");
    ReadStartupTuning(input, loaded);
    Require(loaded.iSdrPeakWindowMs == SDR_PEAK_WINDOW_MIN && loaded.iSdrPeakFloorNits == SDR_PEAK_FLOOR_MIN &&
        !loaded.bSdrPeakSceneCuts, "Startup must retain native registry-only tuning");

    Require(loaded.BadgePosition()==1, "Old enabled badges must default to top left");
    for (unsigned corner : {0u,1u,2u,3u,4u}) {
        MemoryRegistry persisted;
        loaded.SetBadgePosition(corner);
        SettingsPersistence::WriteSettings(persisted,loaded);
        Settings_t readBack;
        SettingsPersistence::ReadSettings(persisted,readBack);
        Require(readBack.BadgePosition()==corner && !readBack.ShowStartupLogo(),"Corner persistence");
    }
    loaded.SetBadgePosition(1);
    MemoryRegistry saved;
    SettingsPersistence::WriteSettings(saved, loaded);
    Require(edition::VerifySavedSettings(saved, loaded) == S_OK, "Save verification");
    Require(saved.values.at(L"ShowEditionOSD") == 1, "Independent OSD persistence");
    Require(saved.values.at(L"ShowStartupLogo") == 0, "Startup logo persistence");
    Require(saved.values.at(L"UseD3D11") == 0 && saved.values.at(L"MfgMultiplier") == 7 &&
        saved.values.at(L"SvdLutStrength") == 67, "Native and Edition write composition");
    Require(!saved.values.count(L"SdrPeakWindowMs") && !saved.values.count(L"SdrPeakFloorNits") &&
        !saved.values.count(L"SdrPeakSceneCuts"), "Registry-only tuning must never be written");
    Settings_t restored;
    SettingsPersistence::ReadSettings(saved, restored);
    MemoryRegistry savedAgain;
    SettingsPersistence::WriteSettings(savedAgain, restored);
    Require(saved.values == savedAgain.values && saved.strings == savedAgain.strings, "Preset roundtrip");

    Require(saved.values.at(L"ResearchDepthMode") == ZIPDEPTH_Disable &&
        !saved.values.contains(L"DepthMode") && !saved.values.contains(L"ZipDepthMode"),
        "Save writes only the research depth preference");
    Settings_t depthSettings;
    Require(edition::DepthModeFromSettings(depthSettings) == ZIPDEPTH_Disable, "Fresh defaults must not opt in");
    MemoryRegistry depthRouting;
    edition::ApplyDepthMode(depthSettings, ZIPDEPTH_Both);
    SettingsPersistence::ReadSettings(depthRouting, depthSettings);
    Require(edition::DepthModeFromSettings(depthSettings) == ZIPDEPTH_Disable, "Absent key must clear reused settings");
    depthRouting.values = {{L"DepthMode", ZIPDEPTH_Both}, {L"ZipDepthMode", ZIPDEPTH_MfgOnly},
        {L"UseZipDepthSr", 1}, {L"UseZipDepthMfg", 1}, {L"UseZipDepth", 1}, {L"MfgZipDepth", 1}, {L"DlssSRDepthMode", 2}};
    SettingsPersistence::ReadSettings(depthRouting, depthSettings);
    Require(edition::DepthModeFromSettings(depthSettings) == ZIPDEPTH_Disable, "Old depth settings are not research opt-in");
    depthRouting.values[L"ResearchDepthMode"] = 0xffffffff;
    SettingsPersistence::ReadSettings(depthRouting, depthSettings);
    Require(edition::DepthModeFromSettings(depthSettings) == ZIPDEPTH_Disable, "Invalid key must not fall back to legacy opt-in");
    for (int mode : {ZIPDEPTH_Both, ZIPDEPTH_DlssSrOnly, ZIPDEPTH_MfgOnly, ZIPDEPTH_Disable}) {
        edition::ApplyDepthMode(depthSettings, mode);
        SettingsPersistence::WriteSettings(depthRouting, depthSettings);
        Require(depthRouting.values.at(L"ResearchDepthMode") == DWORD(mode) &&
            depthRouting.values.at(L"DepthMode") == ZIPDEPTH_Both, "Save writes research preference and preserves legacy keys");
        Settings_t roundTrip;
        SettingsPersistence::ReadSettings(depthRouting, roundTrip);
        Require(edition::DepthModeFromSettings(roundTrip) == mode, "Explicit depth choice did not roundtrip");
    }
    auto wrongDepthMode = saved;
    wrongDepthMode.values[L"ResearchDepthMode"] = ZIPDEPTH_Both;
    Require(edition::VerifySavedSettings(wrongDepthMode, loaded) == E_FAIL, "Save verifies the research depth preference");

    auto corrupt = saved;
    corrupt.values[L"SvdLutStrength"] = 0;
    Require(edition::VerifySavedSettings(corrupt, loaded) == E_FAIL, "Mismatched save rejection");
    saved.values.erase(L"MfgMultiplier");
    Require(edition::VerifySavedSettings(saved, loaded) == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),
        "Missing save key must retain HRESULT");
    MemoryRegistry denied;
    denied.denyWrites = true;
    SettingsPersistence::WriteSettings(denied, loaded);
    Require(FAILED(edition::VerifySavedSettings(denied, loaded)), "Denied writes must not report success");
    for (DWORD raw : {0u, 1u, 4u, 5u, 6u, 7u, 0xffffffffu}) {
        MemoryRegistry key;
        key.values[L"VPSuperResolution"] = raw;
        Settings_t sets;
        SettingsPersistence::ReadSettings(key, sets);
        const int expected = raw == SUPERRES_Always ? SUPERRES_1440p
            : raw < SUPERRES_DLSS_SR ? int(raw) : SUPERRES_Disable;
        Require(sets.iVPSuperRes == expected, "VSR boundary value");
        Require(sets.bDlssSR == (raw == SUPERRES_DLSS_SR), "Legacy combined DLSS mode migration");
    }
    std::cout << "PASS: actual native/Edition settings, preset roundtrip, registry-only tuning, save failures and VSR boundaries; no real registry access.\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL: " << e.what() << '\n'; return 1;
}
