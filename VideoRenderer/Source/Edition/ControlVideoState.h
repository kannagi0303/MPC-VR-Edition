// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "SettingsRegistry.h"
#include "../../../ControlLive.h"
#include <array>

namespace edition::control {
// Fixed wire indices in ControlSettings.v1.txt, including the two optional
// depth slots. They don't follow the display order chosen by the user.
enum Field : unsigned {
    Master, Tone, Memory, Color, Skin, Auto, Flow, Preset, Order, Startup,
    Vsr, Scaling, Sr, Stats, Badges, Details, Motion, Overlay, Corner, Logo,
    Projection, Eye, Vertical, Reprojection, Depth, Count
};
constexpr DWORD bit(Field field) noexcept { return 1u << field; }
constexpr DWORD Display = bit(Corner) | bit(Logo);
constexpr DWORD View = bit(Eye) | bit(Vertical) | bit(Reprojection);
constexpr DWORD GenerationRouting = bit(Flow) | bit(Preset) | bit(Order);
constexpr DWORD Routing = GenerationRouting | bit(Vsr) | bit(Scaling) | bit(Sr) | bit(Projection);
constexpr DWORD Deferred = bit(Startup);

// The flow backend does not use an NGX preset. An order change can reuse
// the session when the next input still matches its size and format.
struct GenerationChange {
    bool engine, replace, order;
    static GenerationChange plan(bool flow, unsigned preset, unsigned processing,
                                 const Settings_t& next) {
        const bool engine = flow != next.FlowOnly();
        return {engine, engine || (!flow && preset != next.MfgPreset()),
                processing != next.iMfgProcessingMode};
    }
    bool drain(bool enabled) const { return enabled && (replace || order); }
};

inline bool valid(const EditionControl::Frame& frame) noexcept
{
    if (frame.changed >> Count) return false;
    for (unsigned i = 0; i < Count; ++i) {
        if (!(frame.changed & (1u << i))) continue;
        const auto v = frame.values[i];
        if (std::trunc(v) != v) return false;
        switch (i) {
        case Tone: case Memory: case Color: case Skin:
            if (v < 0 || v > 100) return false;
            break;
        case Preset:
            if (v != 0 && v != 'A' && v != 'C') return false;
            break;
        case Vsr: case Sr: case Corner:
            if (v < 0 || v > 4) return false;
            break;
        case Vertical:
            if (v < JVR_VERTICAL_MIN || v > JVR_VERTICAL_MAX) return false;
            break;
        case Reprojection:
            if (v < JVR_REPROJECTION_MIN || v > JVR_REPROJECTION_MAX) return false;
            break;
        case Depth:
            if (v < 0 || v > 3) return false;
            break;
        default:
            if (v != 0 && v != 1) return false;
        }
    }
    return true;
}

// Track the override independently of m_Sets so a native save cannot persist
// a CC edit before Apply. The next preview can already follow a queued commit.
struct Generation {
    bool preview = false;
    unsigned requested = 0;
    bool pending = false;
    void consume(const EditionControl::Frame& frame, Settings_t& settings) {
        const bool changed = frame.mode && (frame.changed & bit(Auto));
        if (!changed && !preview) return;
        const unsigned value = changed && frame.values[Auto] != 0 ? 7u : 0u;
        if (changed && frame.mode == 2) settings.iMfgMultiplier = value;
        preview = changed && frame.mode == 1;
        requested = preview ? value : settings.iMfgMultiplier;
        pending = true;
    }
};

inline void applyRouting(Settings_t& s, DWORD mask, const double* v)
{
    if (mask & bit(Flow)) s.SetFlowOnly(v[Flow] != 0);
    if (mask & bit(Preset)) s.SetMfgPreset(unsigned(v[Preset]));
    if (mask & bit(Order)) s.iMfgProcessingMode = unsigned(v[Order]);
    if (mask & bit(Vsr)) s.iVPSuperRes = int(v[Vsr]);
    if (mask & bit(Scaling)) s.bVPScaling = v[Scaling] != 0;
    if (mask & bit(Sr)) {
        s.iDlssSRSourceLimit = int(v[Sr]);
        s.bDlssSRDlaa = s.bDlssSR = s.iDlssSRSourceLimit != 0;
    }
    if (mask & bit(Projection)) s.bJvrFlatView = v[Projection] != 0;
}

// The mailbox sends cumulative previews. Moving another slider must not keep
// restarting the same route. Only admission can clear an outstanding change.
struct RoutingState {
    bool pending = false;
    DWORD previewMask = 0;
    std::array<double, Count> preview{};

    Settings_t effective(const Settings_t& committed) const {
        Settings_t result = committed;
        applyRouting(result, previewMask, preview.data());
        return result;
    }

    void consume(const EditionControl::Frame& frame, Settings_t& committed) {
        const DWORD mask = frame.mode ? frame.changed & Routing : 0;
        if (!mask && !previewMask) return;
        const auto previous = effective(committed);
        if (frame.mode == 2) applyRouting(committed, mask, frame.values);
        previewMask = frame.mode == 1 ? mask : 0;
        for (unsigned i = 0; i < Count; ++i) {
            if (previewMask & (1u << i)) preview[i] = frame.values[i];
        }
        const auto next = effective(committed);
        pending = pending || previous.FlowOnly() != next.FlowOnly() ||
            previous.MfgPreset() != next.MfgPreset() ||
            previous.iMfgProcessingMode != next.iMfgProcessingMode ||
            previous.iVPSuperRes != next.iVPSuperRes ||
            previous.bVPScaling != next.bVPScaling ||
            previous.iDlssSRSourceLimit != next.iDlssSRSourceLimit ||
            previous.bDlssSR != next.bDlssSR || previous.bDlssSRDlaa != next.bDlssSRDlaa ||
            previous.bJvrFlatView != next.bJvrFlatView;
    }
};

inline void displayAndView(Settings_t& s, DWORD mask, const double* v)
{
    if (mask & bit(Corner)) s.SetBadgePosition(unsigned(v[Corner]));
    if (mask & bit(Logo)) s.SetShowStartupLogo(v[Logo] != 0);
    if (mask & bit(Eye)) s.iJvrEye = int(v[Eye]);
    if (mask & bit(Vertical)) s.iJvrVertical = int(v[Vertical]);
    if (mask & bit(Reprojection)) s.iJvrReprojection = int(v[Reprojection]);
}

// A later native save (including a simple stats toggle) serializes the entire
// renderer. Preserve committed CC fields while the active graph still needs its
// old configuration. Never put pending MFG settings into the scheduler's m_Sets.
class SavedEdits {
    EditionControl::Reader commits{0};
    using Values = std::array<double, Count>;
    DWORD pending = 0;
    Values before{}, saved{};
    static Values snapshot(const Settings_t& s, bool enabled, const int* colors)
    {
        return { double(enabled), double(colors[3]), double(colors[1]), double(colors[0]),
            double(colors[2]), double(s.iMfgMultiplier != 0), double(s.FlowOnly()),
            double(s.MfgPreset()), double(s.iMfgProcessingMode), double(s.bWaitForExtendedStartup),
            double(s.iVPSuperRes), double(s.bVPScaling), double(s.iDlssSRSourceLimit),
            double(s.bShowStats), double(s.bShowFeatureBadges), double(s.bShowEditionDetails),
            double(s.bShowMfgMotion), double(s.bShowDepthOverlay), double(s.BadgePosition()),
            double(s.ShowStartupLogo()), double(s.bJvrFlatView), double(s.iJvrEye),
            double(s.iJvrVertical), double(s.iJvrReprojection), double(DepthModeFromSettings(s)) };
    }
public:
    SavedEdits() = default;
    explicit SavedEdits(const wchar_t* channel) : commits(0, channel) {}
    void release(Field field) { pending &= ~bit(field); }

    // A page round-trip must not move a deferred choice into the running graph.
    // A deliberate change back to the running value must override the CC choice.
    void accept(Settings_t& next, const Settings_t& running)
    {
        if (!pending) return;
        const int unused[4]{};
        const auto requested = snapshot(next, false, unused);
        for (unsigned i = Auto; i < Count; ++i) {
            if (requested[i] != saved[i]) pending &= ~(1u << i);
        }
        const auto keep = pending & (Deferred | Routing | bit(Auto));
        if (keep & bit(Auto)) next.iMfgMultiplier = running.iMfgMultiplier;
        if (keep & bit(Flow)) next.SetFlowOnly(running.FlowOnly());
        if (keep & bit(Preset)) next.SetMfgPreset(running.MfgPreset());
        if (keep & bit(Order)) next.iMfgProcessingMode = running.iMfgProcessingMode;
        if (keep & bit(Startup)) next.bWaitForExtendedStartup = running.bWaitForExtendedStartup;
        if (keep & bit(Vsr)) next.iVPSuperRes = running.iVPSuperRes;
        if (keep & bit(Scaling)) next.bVPScaling = running.bVPScaling;
        if (keep & bit(Sr)) {
            next.iDlssSRSourceLimit = running.iDlssSRSourceLimit;
            next.bDlssSRDlaa = running.bDlssSRDlaa;
            next.bDlssSR = running.bDlssSR;
        }
        if (keep & bit(Projection)) next.bJvrFlatView = running.bJvrFlatView;
    }

    void observe(const Settings_t& s, bool enabled, const int* colors)
    {
        EditionControl::Frame frame;
        if (!commits.pollCommit(frame) || !valid(frame)) return;
        const auto current = snapshot(s, enabled, colors);
        for (unsigned i = 0; i < Count; ++i) {
            if (!(frame.changed & (1u << i))) continue;
            before[i] = current[i];
            saved[i] = frame.values[i];
        }
        pending |= frame.changed;
    }

    void merge(Settings_t& s, bool& enabled, int* colors)
    {
        // Also catch commits made during pause, before any original was drawn.
        observe(s, enabled, colors);
        if (!pending) return;
        const auto current = snapshot(s, enabled, colors);
        for (unsigned i = 0; i < Count; ++i) {
            // A native edit or an already-consumed live update supersedes us.
            if (current[i] != before[i] || current[i] == saved[i]) pending &= ~(1u << i);
        }
        auto has = [&](Field f) { return (pending & bit(f)) != 0; };
        if (has(Master)) enabled = saved[Master] != 0;
        if (has(Tone)) colors[3] = int(saved[Tone]);
        if (has(Memory)) colors[1] = int(saved[Memory]);
        if (has(Color)) colors[0] = int(saved[Color]);
        if (has(Skin)) colors[2] = int(saved[Skin]);
        if (has(Auto)) s.iMfgMultiplier = saved[Auto] != 0 ? 7u : 0u;
        if (has(Startup)) s.bWaitForExtendedStartup = saved[Startup] != 0;
        applyRouting(s, pending, saved.data());
        if (has(Stats)) s.bShowStats = saved[Stats] != 0;
        if (has(Badges)) s.bShowFeatureBadges = saved[Badges] != 0;
        if (has(Details)) s.bShowEditionDetails = saved[Details] != 0;
        if (has(Motion)) s.bShowMfgMotion = saved[Motion] != 0;
        if (has(Overlay)) s.bShowDepthOverlay = saved[Overlay] != 0;
        if (has(Depth)) ApplyDepthMode(s, int(saved[Depth]));
        displayAndView(s, pending, saved.data());
    }
};
}
