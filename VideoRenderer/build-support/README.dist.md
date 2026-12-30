# MPC Video Renderer Edition and MPC Audio Renderer Edition

Use **Windows x64** and a player such as MPC-BE x64. You can use either renderer or both. DLSS and optical flow frame generation require a compatible NVIDIA RTX GPU and driver.

## Installation

> **Before you install** — Edition and the original MPC Video Renderer share the same DirectShow CLSID. Only one can be registered at a time.

1. Close the player. Extract the entire ZIP to a folder you plan to keep.
2. Run `MPCControlCenter.exe`. If both renderers are available and unregistered, **Settings** opens with both selected. Choose one or both, click **Register selected**, confirm, and approve the Windows prompt if shown.
3. To add a renderer later, open **⚙ Settings** and click **Register** on its card. You can also edit settings before registration.
4. For video in MPC-BE, go to **View → Options → Video** and select **MPC Video Renderer**. Enable **Use Direct3D 11** on the **Renderer** tab.
5. For audio in MPC-BE, go to **View → Options → Audio** and select **MPC Audio Renderer Edition**. Speaker calibration is off by default. Enter your measurements in Control Center before enabling it.

### Update, move, or uninstall

Close the player first.

- **Update** — Close Control Center, back up custom profiles in `VRProfiles/`, then extract the new package into the same folder.
- **Uninstall** — Open **⚙ Settings** in Control Center. Click **Unregister** on each renderer you want to remove and confirm. To use the original video renderer again, register it after removing Edition.
- **Move** — Unregister both renderers before moving the folder. Close Control Center, move the entire folder, then register the renderers from the new location.

## Edition Extended

### Processing

On Windows 10 or later, turn on **Enable frame generation (Auto)** and choose an **Engine**. Edition uses the source frame rate and display refresh rate to set the target.

- **DLSS MFG** uses NVIDIA DLSS Multi Frame Generation to add intermediate frames.
- **Optical Flow** uses motion in both directions to interpolate the full picture without running DLSS MFG.

Both engines apply motion correction automatically. Edition prioritizes original frames and can skip late generated frames to keep playback in sync.

#### Upscaling and startup

- **DLSS SR / DLAA** sets the largest source resolution eligible for DLSS. For 8-bit SDR video, Edition uses Super Resolution when upscaling and DLAA at native resolution.
- To use **RTX Video Super Resolution**, disable **DLSS SR / DLAA** and select RTX VSR under **Renderer → Super resolution**.
- **Order** controls when upscaling runs. **Upscale first** enlarges the picture before frame generation. **Generate first** generates frames at source size when supported, then upscales the result. Both orders support DLSS SR and RTX Video Super Resolution on compatible playback paths. Changing the order may briefly pause playback.
- **Startup** takes effect the next time you open a video. **Play first** (default) starts playback while features load. **Wait for Extended** prepares enabled features before playback.

#### MFG preset

The **Preset** menu is available only with **DLSS MFG**. Start with **Default (NVIDIA)**. Changing the preset restarts MFG.

| Preset | What it requests |
| --- | --- |
| **Default (NVIDIA)** | Let NVIDIA choose the preset. |
| **A - General** | Use full blending. |
| **C - Performance** | Use lighter blending to reduce processing time. |

Driver overrides can affect which preset is used.

### Display & Diagnostics

- **Show startup logo** plays the Edition title animation when you open a video.
- **Badges** shows the features Edition expects to use, once per video, up to three at a time. Choose **Top left** (default), **Top right**, **Bottom left**, **Bottom right**, or **Off**. The badges follow the logo or appear immediately if the logo is off.
- **Show Edition statistics** adds a compact panel with a buffer timeline when available. Also enable **Show statistics** on the **Renderer** tab.
- **Show debug diagnostics** adds timing and buffer details to the Edition panel.
- **Show optical flow** draws motion arrows over the picture when frame generation is enabled.

A badge such as **24 → 60 FPS** shows the source rate and target rate. Check **Present** in the statistics for the measured presentation rate and **Sync** for the timing offset.

### Video Enhancement

**Enable video enhancement** turns all four SDR effects on or off while keeping their saved strengths. Set any effect to **0%** to disable it individually.

| Control | Effect |
| --- | --- |
| **Color Enhancement** | Applies the SVDLUT color grade. |
| **Memory Color** | Adjusts colors such as sky and foliage. |
| **Skin Tone** | Adjusts skin tones independently. |
| **Adaptive Tone** | Adjusts contrast for the current shot. |

Color Enhancement and Adaptive Tone use buffered frames to analyze each shot in advance. They share scene boundaries to keep color and contrast steady within a shot.

### VR Projection

This group appears when Edition finds an `.ini` profile in `VRProfiles/` next to `MPCVRMFG64.ax`.

For supported progressive SDR full side-by-side fisheye video, enable **Fisheye to flat** and choose the left or right eye for a flat 16:9 view. Use **Vertical framing** to look up (negative) or down (positive). **Reprojection** controls how the view moves. At 0% the image shifts after projection. At 100% the camera tilts instead.

## Package files

| File | Purpose |
| --- | --- |
| `MPCVRMFG64.ax` | DirectShow video renderer |
| `MPCAR64.ax` | DirectShow audio renderer |
| `MPCControlCenter.exe` | Register, unregister and configure the renderers |
| `edition/sr/nvngx_dlss.dll` | NVIDIA runtime for DLSS SR and DLAA |
| `edition/mfg/nvngx_dlssg.dll` | NVIDIA runtime for DLSS MFG |
| `edition/mfg/mpcvrmfg_nvngx.dll` | Edition bridge for DLSS MFG |
| `edition/DirectML.dll` | DirectML runtime for SVDLUT |
| `edition/svdlut-fivek-srgb.dmlgraph` | Color Enhancement graph |
| `VRProfiles/*.ini` | VR projection profiles |
| `LICENSE.md` | Project license and third-party notices |

[Releases](https://github.com/kannagi0303/MPC-VR-Edition/releases) · [Source code](https://github.com/kannagi0303/MPC-VR-Edition)
