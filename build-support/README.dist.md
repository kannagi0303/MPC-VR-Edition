# MPC Video Renderer Edition 0.3.3

Use **Windows x64** and a player that supports MPC Video Renderer. DLSS features require a compatible NVIDIA RTX GPU and driver.

## Installation

> **Before you install** — Edition and the original MPC Video Renderer share the same DirectShow CLSID. Only one can be registered at a time.

1. Close the player. Extract the entire ZIP to a folder you plan to keep.
2. Run `Install_MPCVR_64.cmd` as administrator. Keep `MPCVRMFG64.ax` and the `edition/` folder together.
3. Select **MPC Video Renderer** in your player. In MPC-BE x64, go to **View → Options → Video**.
4. Open the renderer settings. On the **Renderer** tab, select **Use Direct3D 11**.
5. Open **Edition Extended**, choose the features you want, and click **Apply**. Reopen the video.

### Update, move, or uninstall

Close the player first.

- **Update** — Back up any custom profiles in `VRProfiles/`, then extract the new package into the same folder.
- **Move** — Run `Uninstall_MPCVR_64.cmd` as administrator from the old folder. Move the entire folder, then run the install script as administrator from the new location.
- **Uninstall** — Run `Uninstall_MPCVR_64.cmd` as administrator. To switch back to the original renderer, register it again.

## Edition Extended

### Processing

- **DLSS SR / DLAA** sets the largest source resolution eligible for DLSS. For 8-bit SDR video, Edition uses Super Resolution to upscale the picture and DLAA at 1:1.
- **Enable DLSS Multi Frame Generation** turns on automatic frame generation. MFG uses video timestamps and the display refresh rate to decide how many frames to add.
- **Order** controls when upscaling runs. **Upscale then MFG** gives MFG the larger image. **MFG then upscale** lets MFG work at source size when supported. Both options support DLSS SR and RTX Video Super Resolution. Changing the order may briefly pause playback.
- **Startup** takes effect the next time you open a video. **Play first** (default) starts playback while features load. **Wait for Extended** prepares enabled features before playback.

#### MFG preset

Enable MFG to use **Preset**. Start with **Default (NVIDIA)**. Changing the preset restarts MFG.

| Preset | What it requests |
| --- | --- |
| **Default (NVIDIA)** | Let NVIDIA choose the preset. |
| **A - General** | Use full blending. |
| **C - Performance** | Use lighter blending to reduce processing time. |

Driver overrides can affect which preset is used.

### Display Information

To check playback, enable **Show statistics** on the **Renderer** tab and **Show Edition information** under **Edition Extended**. The compact panel shows **Present** (measured presentation rate), **Sync** (timing offset), and a buffer timeline when available.

- **Show debug diagnostics** adds timing and buffer details to the Edition panel.
- **Show OSD** briefly shows active enhancements, the upscale resolution, or the MFG target FPS. The target can differ from **Present**. The statistics panel takes priority while visible.
- **Show optical flow** draws MFG motion arrows from the current source frame to the previous one.

### Video Enhancement

**Enable video enhancement** turns all four SDR effects on or off while keeping their saved strengths. Set any effect to **0%** to disable it individually.

| Control | Effect |
| --- | --- |
| **Color Enhancement** | Applies the SVDLUT color grade. |
| **Memory Color** | Adjusts colors such as sky and foliage. |
| **Skin Tone** | Adjusts skin tones independently. |
| **Adaptive Tone** | Adjusts contrast for the current shot. |

### VR Projection

This group appears when Edition finds an `.ini` profile in `VRProfiles/` next to `MPCVRMFG64.ax`.

For supported progressive SDR full side-by-side fisheye video, enable **Fisheye to flat** and choose the left or right eye for a flat 16:9 view. Use **Vertical framing** to look up (negative) or down (positive). **Reprojection** controls how the view moves. At 0% the image shifts after projection. At 100% the camera tilts instead.

## Package files

| File | Purpose |
| --- | --- |
| `MPCVRMFG64.ax` | DirectShow video renderer |
| `Install_MPCVR_64.cmd` and `Uninstall_MPCVR_64.cmd` | Register or unregister the renderer |
| `edition/nvngx_dlss.dll` | NVIDIA runtime for DLSS SR and DLAA |
| `edition/nvngx_dlssg.dll` | NVIDIA runtime for frame generation |
| `edition/mpcvrmfg_nvngx.dll` | Edition bridge for frame generation |
| `edition/DirectML.dll` | DirectML runtime for SVDLUT |
| `edition/svdlut-fivek-srgb.dmlgraph` | Color Enhancement graph |
| `VRProfiles/*.ini` | VR projection profiles |
| [`LICENSE.md`](LICENSE.md) | Project license and third-party notices |

[Releases](https://github.com/kannagi0303/MPC-VR-Edition/releases) · [Source code](https://github.com/kannagi0303/MPC-VR-Edition)
