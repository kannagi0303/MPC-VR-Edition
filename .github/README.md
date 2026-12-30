![MPC Video Renderer Edition](assets/edition.gif)

![DLSS SR, NVIDIA DLAA, RTX Video VSR, DLSS MFG, Optical Flow Interpolation, Adaptive Tone, Memory Color, Color Enhancement, Skin Tone and VR Projection](assets/technology-badges.png)

**MPC Video Renderer Edition** adds frame generation, upscaling and color controls to [MPC Video Renderer](https://github.com/Aleksoid1978/VideoRenderer).

**Windows x64**

<details>
<summary>Video features</summary>

Frame generation requires a compatible NVIDIA RTX GPU and driver. The main test system uses an RTX 4060 Ti (16 GB) with a 4K 60 Hz display.

- **DLSS SR** reconstructs fine detail when upscaling video to a higher resolution.
- **NVIDIA DLAA** smooths jagged edges at the original resolution.
- **RTX Video VSR** upscales video through the NVIDIA video processor.
- **DLSS MFG** generates intermediate frames and can fill gaps left by repeated frames.
- **Optical Flow Interpolation** tracks motion in both directions to generate frames without DLSS MFG.
- **Adaptive Tone** adjusts contrast as the scene changes.
- **Memory Color** lets you tune familiar colors such as sky blue and foliage green.
- **Color Enhancement** adjusts the overall color palette with an SVDLUT color grade.
- **Skin Tone** lets you fine-tune skin tones separately from the overall color grade.
- **VR Projection** turns one eye of a supported fisheye video into a flat 16:9 view.

</details>

---

![MPC Audio Renderer Edition](assets/audio-edition.gif)

![Speaker Calibration, Natural Stereo, Stereo Surround, Binaural to Speakers, Multichannel Surround, Cinematic Bass, Virtual Bass, Virtual Harmonics, Transient Enhancement and Spatial Separation](assets/audio-badges.png)

**MPC Audio Renderer Edition** uses your speaker layout to widen stereo sound and render 5.1 or 7.1 tracks as virtual surround on **two front speakers**.

**Windows x64**

<details>
<summary>Audio features</summary>

Choose separate modes for stereo and multichannel audio. The renderer switches between them based on the input it receives.

- **Speaker Calibration** estimates EQ compensation from driver sizes, speaker spacing, listening distance and toe-in.
- **Natural Stereo** uses your speaker layout to shape the stereo image while keeping the original left and right mix.
- **Stereo Surround** adds virtual reflections from the ambience in a stereo track while keeping centered sounds in front.
- **Binaural to Speakers** reduces crosstalk between your ears when you play a binaural headphone mix through speakers.
- **Multichannel Surround** places each surround channel in the virtual sound field. Keep 5.1 or 7.1 output enabled in your decoder so the renderer receives each channel separately.
- **Cinematic Bass** adds low-end weight to impacts and bass notes.
- **Virtual Bass** uses audible harmonics to suggest low notes your speakers may struggle to reproduce.
- **Virtual Harmonics** adds bass and treble harmonics and brings out quiet midrange details.
- **Transient Enhancement** sharpens the attack of sounds such as drum hits and footsteps.
- **Spatial Separation** lets you adjust how widely sounds spread across the stereo image.

</details>

---

![MPC Control Center](assets/control-center.gif)

<img align="right" src="assets/control-center-demo.gif" width="320" alt="Control Center switches video presets, opens Audio Renderer and shows speaker placement, EQ and driver sizes.">

**MPC Control Center** brings video and audio settings together in one window. Pin it above your player to see and hear changes as you make them.

**Live adjustments** — Fine-tune color and sound during playback. Click **Apply** to keep your changes or **Cancel** to undo unsaved edits.

**Custom presets** — Click **＋** to save a setup like Cinema or Concert in the demo. Choose **Current** to recall your saved settings.

**Speaker calibration** — Enter distances in centimeters or inches. Check the speaker layout, driver sizes and estimated EQ curves.

**Quick access** — Press **C** while your player is in front and using Video Renderer Edition. Change or disable the shortcut in **Settings**.

**Renderer registration** — Register both renderers together or manage each one separately in **Settings**.

<br clear="both">

---

## Installation

This guide covers **v0.4.0** for **Windows x64**. The ZIP includes Control Center and both renderers. You can use either renderer or both in a player such as MPC-BE x64.

> [!IMPORTANT]
> Video Renderer Edition and the original MPC Video Renderer share the same DirectShow CLSID. Only one can be registered at a time.

1. Close your player. Extract the entire `MPC-VR-Edition.zip` from [Releases](https://github.com/kannagi0303/MPC-VR-Edition/releases) to a folder you plan to keep. For older packages without Control Center, follow the included README.
2. Open `MPCControlCenter.exe`. If both renderers are available and unregistered, **Settings** opens with both selected. Choose the renderers you want, click **Register selected**, confirm, and approve the Windows prompt if shown.
3. In MPC-BE, select **MPC Video Renderer** under **View → Options → Video** for video and **MPC Audio Renderer Edition** under **View → Options → Audio** for audio. Select only the renderers you registered.
4. For video, enable **Use Direct3D 11** on the player's **Renderer** tab. For audio, open **Audio Renderer** in Control Center to configure your speakers.

To add or remove one renderer later, close your player and open **⚙ Settings** in Control Center. Choose **Register** or **Unregister** on that renderer's card and confirm. Unregister both before moving or deleting the folder. To switch back to the original video renderer, register it again after removing Edition.

## Playback settings

See the [package guide](../VideoRenderer/build-support/README.dist.md) for presets, speaker measurements, updates and removal.

### Audio and speaker placement

Choose separate modes for **Stereo source** and **Multichannel source**. For surround tracks, keep 5.1 or 7.1 output enabled in the decoder so Audio Renderer can use each channel.

**Speaker Calibration** is off by default. To try it, measure the distance between your speakers and the distance from each speaker to your listening position. Check the diagram and estimated EQ curve before clicking **Apply**.

### Frame generation and upscaling

In **Video Renderer** in Control Center or **Edition Extended** in the player, turn on **Frame generation** and choose an **Engine**. Edition uses the source frame rate and display refresh rate to set the target.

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

Control Center hides this section by default. You can show it in **Settings**.

For supported progressive SDR full side-by-side fisheye video, **Fisheye to flat** converts one eye to a flat 16:9 picture. Choose an eye, then adjust **Vertical framing** and **Reprojection**. The **VR Projection** controls appear when Edition finds an `.ini` profile in `VRProfiles/` next to `MPCVRMFG64.ax`.

## Build from source

Install the Visual Studio C++ x64 tools. Control Center also requires Rust for Windows x64 (MSVC). All scripts write to the same `dist/` folder. Share only the combined ZIP. The local build folder contains additional research files.

| Build | Script |
| --- | --- |
| Both renderers, Control Center and the combined ZIP | [`build-x64.cmd`](../build-x64.cmd) |
| Control Center only | [`ControlCenter/build-x64.cmd`](../ControlCenter/build-x64.cmd) |
| Video only | [`VideoRenderer/build-x64.cmd`](../VideoRenderer/build-x64.cmd) |
| Audio only | [`AudioRenderer/build-x64.cmd`](../AudioRenderer/build-x64.cmd) |

## References and licenses

- [Research wiki](https://github.com/kannagi0303/MPC-VR-Edition/wiki)
- [NVIDIA DLSS](https://github.com/NVIDIA/DLSS)
- [Project license](LICENSE.md)
- [Third-party licenses](../VideoRenderer/licenses/)

## About the Author

### [かんなぎ (Kannagi)](https://github.com/kannagi0303)

I started this project to try DLSS with the player and renderer I already use. I wanted smoother camera pans and more even frame timing while keeping GPU work low.

I mainly test with MPC-BE on Windows 11, an RTX 4060 Ti 16 GB, and a 4K 60 Hz display.
