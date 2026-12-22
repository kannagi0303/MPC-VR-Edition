# ![MPC Video Renderer Edition](assets/edition.gif)

**MPC Video Renderer Edition** adds DLSS and optical flow frame generation, upscaling, SDR color controls, and VR projection to [MPC Video Renderer](https://github.com/Aleksoid1978/VideoRenderer).

**Download [MPC-VR-Edition](https://github.com/kannagi0303/MPC-VR-Edition/releases)**

[![DLSS SR, DLAA, RTX VSR, DLSS MFG, Optical Flow, Adaptive Tone, Memory Color, Color Enhancement, Skin Tone and VR Projection](assets/technology-badges.png)](#playback-settings)

[Installation](#installation) · [Playback guide](../build-support/README.dist.md) · [Playback badges](#playback-badges-and-statistics) · [Research wiki](https://github.com/kannagi0303/MPC-VR-Edition/wiki)

## Installation

Use **Windows x64** and a player that supports MPC Video Renderer, such as MPC-BE x64. DLSS and optical flow frame generation require a compatible NVIDIA RTX GPU and driver.

> [!IMPORTANT]
> Edition and the original MPC Video Renderer share the same DirectShow CLSID. Only one can be registered at a time.

1. Download the Edition ZIP from [Releases](https://github.com/kannagi0303/MPC-VR-Edition/releases) and extract it to a folder you plan to keep. Leave `MPCVRMFG64.ax` and the `edition/` folder together.
2. Close the player and run `Install_MPCVR_64.cmd` as administrator.
3. Select **MPC Video Renderer** in your player. In MPC-BE, go to **View → Options → Video**.
4. Open the renderer settings. On the **Renderer** tab, enable **Use Direct3D 11**. Choose your features under **Edition Extended**, then reopen the video.

To uninstall, run `Uninstall_MPCVR_64.cmd` as administrator. To switch back to the original renderer, register it again after uninstalling Edition.

## Playback settings

### Frame generation and upscaling

Under **Edition Extended**, turn on **Enable frame generation (Auto)** and choose an **Engine**. Edition uses the source frame rate and display refresh rate to set the target.

| Setting | What it does |
| --- | --- |
| **DLSS MFG** | NVIDIA DLSS Multi Frame Generation adds intermediate frames and can fill gaps left by repeated frames. |
| **Optical Flow** | Uses motion in both directions to interpolate the full picture without running DLSS MFG. |
| **DLSS SR / DLAA** | Sets the largest source resolution eligible for DLSS. For 8-bit SDR video, Edition uses Super Resolution when upscaling and DLAA at native resolution. |
| **RTX Video Super Resolution** | Upscales video through the NVIDIA video processor. Select it under **Super resolution** on the **Renderer** tab with DLSS SR / DLAA disabled. |
| **Order** | **Upscale first** enlarges the picture before frame generation. **Generate first** generates frames at source size when supported, then upscales the result. Both orders support DLSS SR and RTX Video Super Resolution on compatible playback paths. |
| **Startup** | **Play first** (default) starts playback while features load. **Wait for Extended** prepares enabled MFG and DLSS SR features before playback. MFG needs two source frames to start. |

Edition prioritizes original frames. If playback falls behind, it can skip late generated frames to maintain sync. Some playback paths resize the video before MFG even when both upscalers are off.

### SDR video enhancement

Use **Enable video enhancement** to switch all four effects on or off without losing your settings. Each control ranges from **0%** (off) to **100%**.

| Control | Effect |
| --- | --- |
| **Color Enhancement** | Applies the SVDLUT color grade. |
| **Memory Color** | Adjusts colors such as sky and foliage. |
| **Skin Tone** | Adjusts skin tones independently. |
| **Adaptive Tone** | Adjusts contrast for the current shot. |

### Playback badges and statistics

At the start of playback, Edition shows the features it expects to use for the video. The badges appear once, up to three at a time. A label such as **24 → 60 FPS** shows the source rate and the target. To check the actual presentation rate, look for **Present** in the statistics.

Under **Edition Extended → Display & Diagnostics** you can choose what appears on screen.

- **Badges** places the badges in any corner or turns them off. The default is **Top left**.
- **Show startup logo** controls the title animation separately. If you turn it off, the badges appear immediately.
- **Show Edition statistics** adds the compact view and buffer timeline when **Show statistics** is enabled on the **Renderer** tab. **Show debug diagnostics** adds timing and buffer details.
- **Show optical flow** draws motion arrows over the video.

### VR projection

For supported progressive SDR full side-by-side fisheye video, **Fisheye to flat** converts one eye to a flat 16:9 picture. Choose an eye, then adjust **Vertical framing** and **Reprojection**. The **VR Projection** controls appear when Edition finds an `.ini` profile in `VRProfiles/` next to `MPCVRMFG64.ax`.

## Build from source

Install the Visual Studio C++ x64 tools and run [`build-x64.cmd`](../build-x64.cmd). The script rebuilds the renderer and places the local build in `dist/`.

## References and licenses

- [NVIDIA DLSS](https://github.com/NVIDIA/DLSS)
- [Project license](LICENSE.md)
- [Third-party licenses](../licenses/)

## About the Author

### [かんなぎ (Kannagi)](https://github.com/kannagi0303)

I started this project to try DLSS with the player and renderer I already use. I wanted smoother camera pans and more even frame timing while keeping GPU work low.

I mainly test with MPC-BE on Windows 11, an RTX 4060 Ti 16 GB, and a 4K 60 Hz display.
