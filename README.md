<p align="center">
  <img src="https://raw.githubusercontent.com/maddoxhuang/Quaddeck/v2.1.0/assets/QuadDeck.png" width="80" height="80" alt="">
</p>
<h1 align="center">QuadDeck</h1>
<p align="center">
  <strong>Compare up to five videos in one Windows player.</strong><br>
  Line up camera angles on a shared timeline or let each video follow its own queue.
</p>
<p align="center">
  <a href="https://github.com/maddoxhuang/Quaddeck/actions/workflows/windows-build.yml"><img src="https://github.com/maddoxhuang/Quaddeck/actions/workflows/windows-build.yml/badge.svg?branch=main" alt="Windows Build status"></a>
  <a href="CHANGELOG.md#210-2027-01-02"><img src="https://img.shields.io/badge/version-2.1.0-0891b2" alt="Version 2.1.0"></a>
  <a href="#start-playing"><img src="https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-0078d4" alt="Windows 10 / 11 x64"></a>
  <a href="#build-from-source"><img src="https://img.shields.io/badge/C%2B%2B-20-00599c" alt="C++20"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-16a34a" alt="GPL-3.0 licence"></a>
</p>
<p align="center">
  <a href="https://github.com/maddoxhuang/Quaddeck/releases/download/v2.1.0/QuadDeck-2.1.0-win-x64.zip"><strong>Download for Windows x64</strong></a>
  · <a href="https://github.com/maddoxhuang/Quaddeck/releases/download/v2.1.0/SHA256SUMS.txt">SHA-256</a>
  · <a href="https://github.com/maddoxhuang/Quaddeck/releases/tag/v2.1.0">Release notes</a>
</p>

![QuadDeck showing four videos in a grid. The second pane is selected in yellow and four coloured tracks share the Linked timeline.](https://github.com/maddoxhuang/Quaddeck/releases/download/v2.0.0/QuadDeck-2.0.0-preview.png)

*Four synthetic clips in Linked mode. The yellow border identifies V2. The coloured lines above the controls show how far each video has played.*

## Start playing

QuadDeck runs on **Windows 10 and 11 x64** with the [Microsoft Visual C++ v14 x64 runtime](https://aka.ms/vc14/vc_redist.x64.exe). Local playback needs no account.

1. Download the ZIP above. If you're upgrading, [back up your settings](#upgrading-from-18) first.
2. Close any running copy, extract the entire ZIP into a new folder and run `QuadDeck\QuadDeck.exe`. Keep the DLLs and the `shaders` and `licenses` folders beside the player.
3. Press **O** to choose one or more files, or drop them into the window. To browse an Emby server, press **Ctrl+E**.

<details>
<summary>Verify the download in PowerShell</summary>

In the folder containing the ZIP, run the following command and compare the hash with the entry in [SHA256SUMS.txt](https://github.com/maddoxhuang/Quaddeck/releases/download/v2.1.0/SHA256SUMS.txt).

```powershell
Get-FileHash -Algorithm SHA256 .\QuadDeck-2.1.0-win-x64.zip
```

</details>

## Line up two recordings

Suppose a hand clap happens at **12.0 seconds** in the first recording and **13.5 seconds** in the second. The second file has an extra 1.5 seconds at the start.

1. Open both files together. Choose **Linked** on the bottom bar.
2. Open **Controls** and set V2's **Time offset** to **+1.50 s**. Leave V1 at zero.
3. Seek to 12 seconds on the shared timeline. V1 now shows its 12-second frame and V2 its 13.5-second frame.
4. Set a loop around the clap with `[` and `]`. Drag the A and B markers to refine the range. Press **L** to toggle the loop.

A positive offset reads further into a file. A negative offset delays its start. Press **0** to clear every offset. Sync uses media timestamps, so recordings made with drifting clocks may need another adjustment later.

**For a more precise seek**, start dragging on the timeline, then move the pointer upwards without releasing it. Horizontal movement becomes 4, 16 or 64 times finer as you move higher. Release at the time shown in the preview.

## Control a group

Click a picture or choose its number on the bottom bar. Moving the pointer over another picture leaves your selection in place.

| If you want to… | Use | What happens |
| --- | --- | --- |
| Compare the same moment | **Linked** | Seeking moves the videos together, including their individual offsets. |
| Check one clip while the others continue | **Independent** | The bottom timeline shows and seeks only the selected video. |
| Inspect one angle at full size | **Solo** | One pane fills the player. **Show all** restores the grid. |
| Hear two sources together | **Controls** | Enable both audio outputs and adjust their levels separately. |
| Reopen a group later | **Ctrl+S**, then **Ctrl+O** | Save the videos and arrangement as a set. Playing a set starts the videos from the beginning. |

**Controls** puts each video on its own row. From there you can pause it, change its audio track, choose subtitles, adjust speed or switch between Fit, Smart fill, Fill and Stretch. **Smart fill** enlarges the picture until the pane is full, but never cuts more than a tenth of its width or height. Enable **F5 → Audio → Sound follows Solo** to hear only the angle you're inspecting. Returning to the grid restores the previous mix.

## Browse files and Emby

**Local folders.** Press **F6** while playing a file to see its neighbours. Open a subfolder or choose **All videos** to include subfolders. Use **+** to add a clip alongside the current one. When all five panes are occupied, you choose which one to replace.

**Open the list with the mouse.** While a single video plays, hold the pointer at the middle of the window's right edge for a moment. The list closes again after the pointer leaves it.

**Emby.** Press **Ctrl+E** to sign in and **Ctrl+F** to search. Browse the library beside the video or expand it to fill the window. QuadDeck plays the original media directly, so the connection needs to sustain the source bitrate. Selecting the video already playing from another list adopts that queue without restarting the video.

The **Favorites** filter remembers its state separately for each folder and search scope. Changing the search words keeps the choice for that scope. **In progress** lists the half-watched videos of the library or folder you are in. **Sort** can also go by play count, resolution, bitrate or frame rate, and a long list sorted by name has **Go to letter** at the end of that menu. On narrow cards, long titles scroll after a short pause. Point at a video in the Emby list to add it, or to close it if it is already open.

Right-click a video to add it to a playlist or to a new one. On a playlist's page the same menu takes an entry out, and on **Continue watching** it removes a title without losing its position. These commands change data on your Emby server. The audio track and subtitle you pick while an Emby video plays are reported too, so an account set to remember its selections opens the video the same way next time, unless **F5 → Audio → Preferred audio language** asks for another audio track.

With a server that marks them, **Skip intro**, **Skip credits** and **Skip commercials** appear over the picture at the right moment. Nothing is skipped until you click.

Videos added one at a time from a folder or Emby start in **Independent** mode. Each keeps its own queue. Switch to **Linked** and seek once to align them by elapsed time. For example, a seek to ten minutes positions both a short clip and a long one ten minutes in, before offsets.

## Find a line of dialogue

Choose a text subtitle track and press **Alt+E**. The list follows the current line. Click a line to replay it, or pause at the moment you hear it, right-click the matching line and choose **Line up with now**. **Reset sync** clears the adjustment. The subtitle file stays unchanged.

- SRT, WebVTT, ASS and SSA text can be browsed. Embedded tracks populate as the video plays.
- Embedded picture subtitles can be displayed, but have no text to list.
- Missed a line with subtitles off? Step back with `←`. They appear until about three seconds past where you were. **F5 → Subtitles → Show after skipping back** turns this off.
- To find videos with external subtitles, enable **F5 → General → Filter by external subtitles**, then choose **External subs** in the folder or Emby toolbar.

## Keyboard shortcuts

| Action | Default keys |
| --- | --- |
| Play or pause · restart | `Space` · `Home` |
| Seek 5 seconds · 30 seconds | `←` / `→` · `Ctrl+←` / `Ctrl+→` |
| Toggle audio for V1 through V5 | `1` through `5` |
| Show one pane · return to the grid | `Shift+1` through `Shift+5` · `Shift+0` |
| Cycle through Solo views | `Tab` / `Shift+Tab` |
| Toggle subtitles · browse dialogue | `Alt+H` · `Alt+E` |
| Previous or next file | `Page Up` / `Page Down` |
| Toggle fullscreen · keep the bar visible | `Alt+Enter` · `U` |
| Open settings · reassign a key | `F5` · **F5 → Keys** |

## Picture and performance

QuadDeck uses FFmpeg and Direct3D 11. **F5 → Video** shows the active renderer, graphics adapter and output mode. Start with automatic decoding. If a file displays incorrectly, try software decoding. Playing several high-resolution files at once increases decode, graphics memory and storage demands.

- **HDR.** With Windows HDR enabled on a compatible display, the player can output HDR10 and HLG as 10-bit PQ. On SDR displays it tone maps HDR video. Dolby Vision Profile 5 is unsupported.
- **RTX Video.** Super Resolution and HDR are optional settings under **F5 → Picture**. They depend on the GPU, driver and display configuration.
- **NVIDIA VFX.** Frame generation targets 60 fps for eligible lower-frame-rate video. AI denoising runs before frame generation. Both are off by default and apply to a single video or Solo. Frame generation needs a GeForce RTX 40 or 50 card and denoising an RTX 20 or newer, both with driver 570.65 or later. **The portable ZIP does not include NVIDIA's runtime libraries.** Choose **F5 → Picture → NVIDIA runtime → Download** to fetch about 228 MB from NVIDIA, under NVIDIA's license terms. The files go to `%LOCALAPPDATA%\QuadDeck\nvvfx`, so they stay when you replace the player. Delete that folder to remove them. Libraries placed by hand in `nvvfx\libs` beside the executable still take priority.
- **Network folders.** Read-ahead buffering helps with short drops in transfer speed. It cannot compensate for a connection consistently slower than the combined bitrate.

## Upgrading from 1.8

Back up `%LOCALAPPDATA%\QuadDeck\settings.qconfig`, `videosets.qsets` in the same folder and any visual presets. Portable copies run by the same Windows user share these files.

Version 2.1.0 uses the same settings format as 2.0.0 and 2.0.1. All three read 1.8 settings and write **QCONFIG 34**. Version 1.8 cannot read the newer settings. Video sets remain **QSETS 1** and presets remain **QSTYLE 4**. The former global Favorites filter starts off in each folder so you can choose where to use it.

See the [changelog](CHANGELOG.md) for the full release history.

## Build from source

Install Git, CMake 3.24 or later, and Visual Studio 2022 Build Tools with **Desktop development with C++**, MSVC v143 and a Windows SDK. Run this command in PowerShell from the repository root.

```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build-windows.ps1
```

The script sets up or reuses `%USERPROFILE%\vcpkg` and produces `dist\QuadDeck\QuadDeck.exe` and `dist\QuadDeck-2.1.0-win-x64.zip`.

## Help and credits

[Report a problem](https://github.com/maddoxhuang/Quaddeck/issues) with the version, steps to reproduce it and what you expected to see. If you share an excerpt from `QuadDeck.log`, remove personal paths, media names, server addresses and credentials first.

[GridPlayer](https://github.com/vzhd1701/gridplayer) inspired the multi-video layout. Smart Vibrance Plus adapts the SDR algorithm from [Smart Vibrance for ReShade](https://github.com/aston89/Smart-vibrance-for-reshade).

QuadDeck is distributed under the [GNU GPLv3](LICENSE).
