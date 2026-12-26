# MultiAudio Nouva

Nouva sends one Windows audio source to several speakers. Open it from the notification area beside the clock. Adjust a speaker, add another, or check the timing without leaving your music or movie.

**[Download the Windows x64 installer](https://github.com/quorraa/MultiAudio-Nouva/releases/download/v1.1.4/MultiAudioNouva-1.1.4-win-x64-setup.exe)** · [First steps with pictures](docs/first-steps.md) · [Portable ZIP](https://github.com/quorraa/MultiAudio-Nouva/releases/download/v1.1.4/MultiAudioNouva-1.1.4-win-x64-portable.zip) · [Release and checksums](https://github.com/quorraa/MultiAudio-Nouva/releases/tag/v1.1.4)

**New in 1.1.4** · [Over player](#watch-a-delayed-picture) now keeps the delayed picture at the original window resolution whenever graphics memory allows. Check the resolution and capture limit in **Picture**.

The primary app is a single **Windows x64 executable** built in C++20 with a statically linked C++ runtime. It uses Windows audio, graphics and shell APIs. There is no .NET installation, browser engine, local web server, package restore or separate Visual C++ redistributable required to run it. The [Astra and WPF fallback](WebUI/README.md) remains available separately.

![Nouva mixer showing three example speakers, per-speaker levels, mute and delay, and the fixed transport](docs/screenshots/native/mix.png)

*The screenshots in this guide use the actual widget renderer with synthetic devices and levels.*

## First launch

[Download the captioned setup video (1:55, MP4)](https://github.com/quorraa/MultiAudio-Nouva/releases/download/v1.1.0/MultiAudioNouva-1.1.0-setup-guide.mp4) · [English subtitles (SRT)](https://github.com/quorraa/MultiAudio-Nouva/releases/download/v1.1.0/MultiAudioNouva-1.1.0-setup-guide.en.srt)

Use Windows 10 version 2004 or later, or Windows 11, on x64. The build targets Windows SDK 10.0.19041 or newer. Verification was on Windows 11.

1. Run the installer and select **Next**. Choose any optional shortcuts, then select **Next** again to install. Leave **Open Nouva** checked and select **Finish**. For the portable edition, extract the ZIP and run `MultiAudioNouva.exe`.
2. In the setup guide choose **Loopback** to copy an existing playback device to additional speakers. For timing control over every speaker, use **VB-CABLE**. Send the player to **CABLE Input** and choose **CABLE Output** in Nouva. **Test tone** lets you try the app without a driver or player.
3. Select **Choose speakers**, check your physical speakers and turn down their volume before pressing **Test**. Select **Review setup**, then **Save and open Mix**. Start your music and press **Play**. Raise Master gradually.

The [illustrated setup guide](docs/first-steps.md) includes driver installation, how to undo a routing change, and help for silence or echoes. To repeat setup, stop playback and press **Ctrl + G** in Nouva or use the tray menu's **Setup guide**. A saved mix opens directly. Both editions use the same per-user profile.

The [1.1.4 release](docs/releases/v1.1.4.md) is unsigned. Windows may display a publisher warning. Compare your download with the [SHA-256 checksums](https://github.com/quorraa/MultiAudio-Nouva/releases/download/v1.1.4/MultiAudioNouva-1.1.4-SHA256SUMS.txt). Quit any running copy before updating. The installer also adds **Nouva first steps** to Start for offline help.

Click the reel icon to open or hide the widget. Check the Windows tray overflow if the icon isn't beside the clock. Pin keeps the widget open when you click elsewhere. Hiding it leaves playback running. Right-click the icon for transport, Dim, Picture, device refresh and **Quit Nouva**.

## Get sound to the right speakers

1. Turn the master down for the first check. Select the source at the top of **Mix**. Choose a recording input, a playback device under **Loopback**, or the internal 440 Hz test tone.
2. Select **Add output** for each speaker. Start with one, press **Play**, and raise the level gradually. You can add, replace and remove speakers while playing.
3. Drag the master or a speaker fader. Select a number for exact entry. Each row has mute, solo and a delay control from 0 to 2,000 ms. Hold the plus or minus button to repeat. Shift changes the step to 10 ms.
4. Select the speaker name to replace its device. The three-dot menu offers a short identification tone, a custom name and icon, reference selection, reset and removal. The identification tone respects the current level, mute, solo and Dim, including when playback is stopped.

**For music with VB-CABLE**, send the player to **CABLE Input**, select **CABLE Output** as the recording source at the top of Mix, and add your physical speakers below. If Windows already uses CABLE Input as its default playback device, the player can stay on Default. To send only one app to the cable, use the Windows volume mixer to set its playback device. Keep Windows "Listen to this device" off for the cable to avoid a second copy.

**For Windows loopback**, select the playback device carrying the mix. That device still plays the original audio. Use a source you don't also hear directly when you want all speakers under Nouva's timing control.

Nouva blocks routing a loopback endpoint into itself and recognizes common virtual cable pairs. Avoid other routes that feed an output back to its input, including a live microphone near its own speakers. Nouva leaves the Windows default devices and endpoint volume settings alone.

## Match the speakers

[Open the Timing screenshot](docs/screenshots/native/timing.png) · [Open the Activity screenshot](docs/screenshots/native/activity.png)

| Profile | Base queue target | When to try it |
| --- | ---: | --- |
| Live | 32 ms | Video, games and responsive controls. Requests shorter audio periods where supported. |
| Music | 64 ms | Default for everyday listening. |
| Stable | 140 ms | Give the engine more room when the PC is busy or playback breaks up. |

The target is part of the audio path. The engine can increase it for a device's period. Speaker delay, driver buffering and wireless processing also affect what reaches your ears. **Activity** shows each output's queue, rate correction in parts per million, gap count, mix rate, period and retries. A missing speaker keeps its settings. If the preferred timing reference is missing, another playing output takes over until it returns.

- **By ear** — While playing, open **Timing** and turn on **Play clicks**. Listen to two speakers at a time. Add delay to the earlier one. Four pitches repeat in output order and every fourth beat begins a new accented group.
- **One-time check** — Choose a room microphone, place it at your listening position, and select **Measure**. Confirm before any sound plays. Music fades down for one short rising sweep and one falling sweep per audible speaker. Review arrival, confidence and the proposed delay before selecting **Apply delays**. With a single match, **Use for picture** saves the arrival estimate and leaves the speaker delay alone.
- **Optional live checks** — With playback running and a microphone selected, use **Live sync off** to choose **Monitor only** or **Auto-align**. Confirm to enable brief, periodic microphone checks. Quiet probes can be audible. Monitor reports readings. Auto-align adds temporary delay only after a complete, sufficiently confident check. Stop live sync or stop playback to restore the manual values. This mode always starts off.

Room-check audio is processed in memory. No microphone recording is saved by the native app. Quality depends on the room, microphone, source content and the devices' own processing.

**Everyday use with wireless speakers** — Start with Music and leave Live sync off. Let the speakers wake up before measuring. If only some speakers match, keep your previous delays and repeat in a quieter room. Once they all match, apply the delays and listen normally. Nouva remembers the values. A wireless speaker can reopen with different latency. If you hear an echo after reconnecting, measure again. If you hear dropouts under load, check the gap counters in Activity and try Stable.

## Watch a delayed picture

![Picture controls with Follow speakers and Over player selected](docs/screenshots/native/picture.png)

For **YouTube in Firefox on one screen**, leave **Over player** selected. Nouva delays the picture while Firefox handles the mouse and keyboard.

1. Start the audio route in Nouva. Open your video in Firefox and keep that tab selected.
2. In **Picture**, leave **Follow speakers** and **Over player** selected. Click **Choose a window** and pick Firefox.
3. Use YouTube's own full-screen button. The delayed picture follows the player. Move over the video to reveal the timeline, mute, captions and settings. Firefox gets your input immediately. Give the picture time to show the result before clicking again.
4. Open **Picture** from the tray to adjust timing. If the picture leads the sound, increase the delay. If it lags, decrease the delay. Follow mode saves that adjustment as a trim. **Fixed delay** holds an absolute 0 to 3,000 ms.
5. Right-click Nouva's tray icon and choose **Stop viewer** to remove the delay while keeping sound running.

**Check the picture quality** in the [status line below Over player](docs/screenshots/native/picture-native.png). **Native 2560 × 1440** means each captured pixel is shown at its original size. The dimensions describe the player window. YouTube's quality menu still controls the video stream. **Up to 60 fps** is the capture limit. If graphics memory is tight, Nouva lowers the capture rate first. **Scaled to** shows the smaller stored size if necessary. The picture delay stays in effect.

**For a second display**, choose **Separate viewer**. You can switch modes during viewing. Move the copy to the other screen and use the original player for its controls. In the copy, **Left** and **Right** adjust delay by 10 ms. Hold **Ctrl** for 1 ms. **F11** toggles full screen. **Esc** leaves full screen or closes the copy. **Shift + right-click** reopens Picture.

The estimate uses the longest audible route's current queue and either its room measurement or reported device latency. It cannot see every delay inside a TV, Bluetooth speaker or display. A 1 ms control step is finer than most display frame intervals. Keep the source open and restored. Protected content may appear black. The viewer copies picture only and does not record or transmit frames.

**Coming from 1.1.0?** You can now cover Firefox on one screen. If you used to double-click Nouva's separate window for full screen, use **F11** there instead. In **Over player**, use the player's own controls.

## Keys and command line

| In the widget | Action |
| --- | --- |
| Space | Start or stop with no button focused. Activate a focused button. |
| D | Toggle temporary -20 dB Dim |
| Ctrl + G | Open Setup guide while stopped |
| Ctrl + 1 through 4 | Mix, Timing, Picture, Activity |
| Tab / Shift + Tab | Move among visible controls |
| Arrows / Shift + arrows | Fine or larger changes to the focused number or slider |
| Enter / Escape | Activate or confirm / cancel an edit, go back or hide |
| Page Up / Page Down | Scroll on smaller screens or with many outputs |
| F1 | Show the shortcut guide |

```powershell
$app = '.\dist\native\win-x64\MultiAudioNouva.exe'
& $app --show
& $app --setup
& $app --tray
& $app --quit
```

Launching again opens the existing widget for the same profile. `--tray` starts hidden. `--independent --tray` asks Windows Explorer to launch the app from a terminal that may be torn down. `--config "C:\path\profile.json"` selects a separate profile, disables import and scopes show/quit to that profile. The folder must be writable for settings to persist.

## Settings and fallback

Nouva starts stopped. On the first ordinary launch it tries a read-only import from `%LOCALAPPDATA%\MultiOutputAudioTester\config.json`. Assigned, distinct devices, names, icons, gains, delays, test-tone choice, microphone selection and the reference carry over where supported. Empty placeholders are omitted and gains are rounded to whole percentages. No microphone monitoring or capture starts automatically. Missing devices stay assigned.

Native changes go to `%LOCALAPPDATA%\MultiAudioNouva\settings.json`. Settings are replaced atomically. If the file is unreadable, saving is disabled so you can recover it. If a write fails, the widget offers a retry. **Activity** opens this folder and the recent session log. The bounded `settings.json.session.log` is replaced each run. An explicit log export writes `last-session.txt`. Logs can include local device names. Window titles and captured media are excluded.

To go back, quit Nouva and [run Astra or WPF](WebUI/README.md). They continue to use their original settings and .NET audio engine. Native changes aren't copied back.

## Build and verify

Install Visual Studio Build Tools with the **Desktop development with C++** workload, x64 MSVC with C++20 support, and a recent Windows SDK including C++/WinRT headers. Run from the repository root in PowerShell.

```powershell
.\scripts\build-native.ps1 -Test
.\scripts\publish-native.ps1
```

The first command builds the executable and runs deterministic checks. The second builds, tests and verifies the one-file ZIP. Add `-Installer` to the publish command for optional Inno Setup 6 packaging. [Native development and testing](docs/native-development.md) covers opt-in desktop, virtual audio, graphics, accessibility, recovery and hardware checks.

For maintainers, see [AGENTS.md](AGENTS.md), [product goals](PRODUCT.md), [design system](DESIGN.md), [Astra backend findings](docs/astra-backend-review.md) and the [archived 0.76.0 notes](docs/releases/v0.76.0.md).
