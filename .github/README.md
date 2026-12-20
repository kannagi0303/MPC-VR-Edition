# MPC Video Renderer Edition

MPC Video Renderer Edition adds NVIDIA DLSS frame generation, upscaling, SDR color controls, and VR projection to [MPC Video Renderer](https://github.com/Aleksoid1978/VideoRenderer).

Download [MPC-VR-Edition](https://github.com/kannagi0303/MPC-VR-Edition/releases)

Read the [research wiki](https://github.com/kannagi0303/MPC-VR-Edition/wiki)

## Installation

Use **Windows x64** and a player that supports MPC Video Renderer, such as MPC-BE x64. DLSS requires a compatible NVIDIA RTX GPU and driver.

> [!IMPORTANT]
> Edition and the original MPC Video Renderer share the same DirectShow CLSID. Only one can be registered at a time.

1. Download the Edition ZIP from [Releases](https://github.com/kannagi0303/MPC-VR-Edition/releases) and extract it to a folder you plan to keep. Leave `MPCVRMFG64.ax` and the `edition/` folder together.
2. Close the player and run `Install_MPCVR_64.cmd` as administrator.
3. Select **MPC Video Renderer** in your player. In MPC-BE, go to **View → Options → Video**.
4. Open the renderer settings. On the **Renderer** tab, enable **Use Direct3D 11**. Choose your features under **Edition Extended**, then reopen the video.

To uninstall, run `Uninstall_MPCVR_64.cmd` as administrator. To switch back to the original renderer, register it again after uninstalling Edition.

## Playback settings

See the [playback guide](../build-support/README.dist.md) for setup and update instructions.

### Frame generation and upscaling

| Setting | What it does |
| --- | --- |
| **DLSS Multi Frame Generation (MFG)** | Adds frames based on video timestamps and the display refresh rate. Edition can skip repeated frames when MFG can fill the gap. |
| **DLSS SR / DLAA** | Sets the largest source resolution eligible for DLSS. For 8-bit SDR video, Edition uses Super Resolution when upscaling and DLAA at 1:1. |
| **Order** | Choose **Upscale then MFG** to give MFG a larger image or **MFG then upscale** to work at source size when supported. Both orders support DLSS SR or RTX Video Super Resolution on compatible playback paths. |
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

### Display information

- **Show statistics** on the **Renderer** tab opens the statistics panel. Turn on **Show Edition information** for the compact view and buffer timeline. **Show debug diagnostics** adds timing and buffer details.
- **Show OSD** briefly shows active enhancements and the MFG target FPS. To check the actual presentation rate, look for **Present** in the Edition statistics. The statistics panel takes priority over the OSD.
- **Show optical flow** draws MFG motion arrows.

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
